# Architecture

## Layers

1. **engine**: lock-free real-time core. `AudioBuffer`, `Processor`, `Graph`
   (topological order, no allocation in `process`).
2. **session**: tracks, clips, regions, tempo map, versioned serialization.
3. **io**: WAV/BWF now; AAF, OMF, MIDI, MusicXML later.
4. **plugins**: format-agnostic host interfaces, bridge protocol.
5. **ui**: Dear ImGui (immediate mode) on GLFW + OpenGL, separate targets (`wezt_ui` library, `wezt-studio` app), talks to the engine through a command queue. See `UI.md`.

## Real-time rules

No heap allocation, locks, or I/O on the audio thread. UI to engine communication goes
through SPSC queues. Graph edits build a new plan on the UI thread and swap atomically.

## Interchange (what exists today)

- Native session: a plain-text `key=value` file (header with sample rate, channels and block size, then tracks, clips, buses, plug-in
  state). It is read defensively (damaged headers are refused with a message), and loading is covered by the session tests. There is
  no migration framework yet; an old file is read by the same code, and keys it does not know are ignored.
- Audio: WAV/BWF read and write (`io/wav`), MP3 read (minimp3, for the start-up sound and imports). AIFF headers are read by the
  Workspace window only. **FLAC and AIFF audio are not read or written.**
- Timelines: **OpenTimelineIO (.otio) and CMX3600 EDL** import/export (`io/interchange`; see FEATURE_COVERAGE.md for what travels).
  MIDI files are read and written (`music/midi`). **AAF/OMF** (closed Avid/Microsoft containers) and **MusicXML** are not built.
- Mixdown for hand-off: offline bounce and Commit/Freeze to new tracks exist (see FEATURE_COVERAGE.md); there is no one-click export of all tracks as separate stems yet.
