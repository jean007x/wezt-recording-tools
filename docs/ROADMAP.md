# Roadmap

## Logic-style features: where each stands

Updated against the code. "Built" means implemented and covered by an automated test; details and limits are in FEATURE_COVERAGE.md.

| Feature | Status |
|---|---|
| Live Loops (clip-launch grid) | not built |
| Drummer / Session Players (generative backing) | built (bass, keys, pad, drums that follow chords and tempo) |
| Flex Time and Flex Pitch | partly: elastic stretch/pitch shift on clips and tracks, loop/time trim, and a note-level Pitch Editor for monophonic clips (not polyphonic, not ARA) |
| Smart Tempo (tempo detection and following) | not built (the local assistant measures tempo; Beat Detective moves slices to a grid; nothing follows a recording's tempo) |
| Step Sequencer and pattern regions | not built |
| Stem splitting | built as local DSP (4 or 6 stems, rough); an optional Demucs hook exists and is untested |
| Built-in synths and sampler | built (Wezt Synth, Sampler) |
| Saturation and amp/pedalboard effects | not built (built-in effects: EQ, compressor, limiter, stereo width, plus offline effects) |
| Score editor | built (view only; edit in the piano roll) |
| Track stacks / summing stacks | partly: buses and Routing Folders; no stack with collapse/expand |
| Ableton Link sync | not built |

## Phases (updated)

1. **Engine**: graph, session model, WAV/BWF, offline render (done in scaffold)
2. **Real-time**: audio I/O (WASAPI/ASIO, CoreAudio), transport, recording, stacks
3. **Editing and interchange**: waveform editing, warp, OTIO/EDL/MIDI import-export (AAF/OMF not built), clips
4. **Plugins and instruments**: VST3, CLAP, AU hosting, 32-bit bridge, built-ins
5. **ML and notation**: stems, score editor
6. **UI** (Dear ImGui, replacing the earlier Qt plan) in parallel from phase 2
