# User interface

Wezt's UI is written in C++ with [Dear ImGui](https://github.com/ocornut/imgui) (MIT). It replaces the
earlier plan of using Qt.

Why: ImGui is immediate-mode. It keeps no widget tree in memory, draws straight from the session data,
and uses no UI framework runtime. The desktop app sleeps until an input event arrives unless something
is moving (playback, meters, a drag), so an idle session costs almost no CPU. The UI is in the same
language as the engine, so meters, waveforms and the engine share data with no bridge.

This is **not** a copy of the Pro Tools interface. The workflow is the same kind (Edit window, Mix
window, transport, tools, edit modes) and the default keys match the published Pro Tools shortcut
table, but the layout, drawing, colours and names are our own (see `CLEAN_ROOM_POLICY.md`).

## Windows

| Window | What it does |
|---|---|
| Transport bar | counter (time or bars/beats), play, record, loop, rewind/forward, edit mode, tool, **+ / - / Dup** track buttons, tempo |
| Edit | track list and timeline with waveforms, selection, playhead, fades, grid; tools: Zoom, Trim, Select, Grab, Smart |
| Mix | one strip per track: inserts, sends, pan, fader, meter, output; aux buses and the master |
| Sampler | CLASSIC / ONE SHOT / SLICE tabs, stereo waveform with draggable flags, key tags, slice strip, LFO 1/2 + mod matrix, Pitch, Filter and Amp panels, keyboard (see below) |
| Extensions menu | Stem Separator, Pitch Editor, Interchange (OTIO/EDL), Workspace, HeadFit, Routing Folders, partner sound libraries and more: each opens its own window (see FEATURE_COVERAGE.md) |
| Immersive panner | speaker layout, objects in top and side view, estimated speaker levels, ADM BWF export, loudness measurement |

## Keyboard

Everything in `src/ui/commands.cpp`. Open View > Keyboard shortcuts for the live table. Commands that are
not implemented yet appear dimmed and say so in the status bar instead of doing nothing. Commands
built so far include: online playback (the transport follows MIDI Machine Control play/stop/record/locate and the realtime start/stop bytes from the connected MIDI keyboard or controller port while Online is on; MMC sysex is read on macOS and Linux raw MIDI only, because the Windows backend ignores sysex, where only the realtime start/stop bytes work), consolidate (the selected range or clip, rendered to one new WAV with gain, fades and gain line; no inserts), bounce track and commit track (the track alone with inserts, fader and master processing, rendered to a new track; commit also mutes the original), loop record (loops the selection and records every pass as its own take; the newest plays and earlier ones stay muted; a take now also ends whenever the playhead jumps), play at half speed (Shift+Space; audio and MIDI at half speed with blended in-between samples; automation timing is approximate; not while recording), close
session (= new session), open recent (last 8 saved or opened sessions, also listed in the Open dialog), big counter
window, scroll to track, snap-to-grid toggle (snaps in any edit mode), restore selection (the one before the latest
change), group tracks (the armed tracks, or the selected track with its neighbour), Scrubber tool (drag to hear the
audio under the pointer; plays while the mouse is down), Pencil tool (drag over a clip to draw its gain line freehand,
top of the lane +12 dB to bottom -36 dB). Earlier: clip mute, trim clip to selection / start or end to the playhead,
insert silence (one second without a range), repeat, heal separation, stop record, pause, zoom toggle. Cut, copy and paste work on a selected range (all clips in it on the selected track, trimmed to it, with fades and gain line kept on their own edges) or, with no range, on the selected clip; paste lands at the playhead on the selected track and overwrites what is underneath (locked clips are left alone). Audio does not go to the system clipboard.

## Building

```
cmake -S . -B build -DWEZT_BUILD_UI=ON -DWEZT_IMGUI_DIR=/path/to/imgui -DWEZT_GLFW_DIR=/path/to/glfw
cmake --build build
./build/wezt-studio --demo
```

Without GLFW, `wezt_ui_snapshot` still builds: it draws one frame on the CPU into an image, which is
how the layout is checked on machines with no display. `wezt_ui_test` runs the UI logic headless.

## Status

Checked here: all of the UI logic (commands, keys, clip editing, track add/remove/duplicate, every window
drawing for several frames) under ASan and UBSan, and the layout through CPU-rendered screenshots.
**Checked in CI:** `wezt-studio` (GLFW + OpenGL) builds and the UI test passes on Linux, Windows and macOS runners.
**Not checked:** the window on a real display and the app on a real desktop. Expect small fixes.

Known limits: structural edits (add/remove/duplicate track, inserts, sends) stop the audio device for
a moment, because the graph may only change while it is stopped. File paths are typed in a text box
(no native file dialog yet). MIDI works: parts are edited in the Piano Roll and Score windows and played through the
Sampler, Wezt Synth or a hosted VST3/CLAP instrument; a hardware MIDI keyboard plays the selected part's instrument
(see "MIDI keyboard" below). While the transport records, notes played on the keyboard are captured into the selected MIDI part (beats from the timeline start) and added as one undo step when recording stops. **Real-Time Properties** (Piano Roll, under the part toolbar): transpose, velocity, length % and quantize applied when the part plays, without changing its notes; saved with the session. **MIDI Out**: choose an output next to the keyboard chooser in the Piano Roll; the keyboard's notes (thru) and the MIDI parts are then sent to it, with all-notes-off on every channel when playback stops or jumps. The parts are sent at the timing of the program's frame (a few milliseconds), not sample-accurately. The Windows and macOS output backends are written but have not been run on those systems.

## Look

Graphite panels, one azure accent, a track colour per track (header band, clip body, mixer strip label),
glossy transport buttons with drawn icons, an LCD-style counter, segmented LED meters and a fader with a
dB scale. Everything is drawn with ImGui primitives in `src/ui/style.h`; the colours, shapes and layout
are our own and not copied from any other product, so the look is in the same *style* as professional
DAWs but is not a reproduction of any one of them.

Font: Roboto Medium (Apache License 2.0, shipped with Dear ImGui), embedded in `src/ui/font_roboto.inc`.

## Sampler window

Layout: mode tabs, file name, snap and zoom, a menu (load sample, patches, multi-sample zones); a stereo
waveform with start / end / loop flags (Classic, One Shot) or slice flags with numbers (Slice); key tags
under each slice; a control strip for the mode; then four panels: LFO (LFO 1, LFO 2, mod matrix), Pitch,
Filter and Amp, with knobs and AHDSR envelope graphs; and an on-screen keyboard.

- **Classic** pitches one sample across the keyboard (optional loop with crossfade, reverse, root key).
- **One Shot** is the same, but the sample plays through and ignores key release.
- **Slice** cuts the sample at detected transients (or into equal parts) and puts the slices on keys from a start
  key, chromatic or white keys only. Drag a flag to move a cut; Snap pulls it to a transient or the beat grid.
  Gate plays a slice while the key is held, Play to End lets it finish.
- **LFOs:** shape, rate or tempo sync, fade-in, phase, bipolar/unipolar, poly/mono, key trigger; each can
  drive pitch, filter cutoff and level, scaled by mod wheel or velocity.
- **Pitch:** coarse, fine, glide, pitch envelope, key tracking switch, bend range. **Filter:** LP/HP/BP 12 dB,
  cutoff, resonance, drive, envelope depth, keyscale, envelope and velocity. **Amp:** pan, polyphony,
  mono/legato, volume, envelope, velocity.

**From Clip** loads the clip selected on the timeline as the sample **Record** takes the audio input straight into the sampler (a throwaway track records and is removed afterwards). **Follow Tempo** (with the tempo the sample was recorded at) time-stretches the sample offline to the project tempo with the Elastic Audio engine, keeping the pitch; press it again after the tempo changes. The patch still refers to the original file, so a reloaded patch has the unstretched sample. The filter types are 12 dB LP/HP/BP only; there are no other filter models.

## Main window layout

Top to bottom: title strip ("Edit: <session>"); toolbar; overview strip; the work area; a bottom tab bar.

- **Toolbar, row 1:** edit modes in a dark green box (Shuffle, Spot, Slip, Grid; the active one is lit; in Spot mode a click on a clip opens the **Spot** dialog to set its exact start, also Shift+F3; **Extensions** menu (Stem Separator with six, four or high-quality four stems; Sound Library; Partner Libraries; Wezt HeadFit headphone monitor; session-wide windows not tied to a track); **Batch Rename**, Shift+F2, renames clips and optionally their files in the project's audio folder; **MPE** switch next to the MIDI chooser; **Project Browser** (Ctrl+Alt+Shift+O) lists the sessions in a folder; **Freeze / Unfreeze** (Ctrl+Alt+Shift+F) renders the selected track to a new "(frozen)" track and mutes the original, and brings it back; **Clip colours** (swatches in the Clip FX window, Ctrl+Alt+K); **Time Operations**, Ctrl+Shift+T, inserts or cuts time across every track, its automation and the markers; **Capture Clip**, Ctrl+R, makes the selected range its own clip; a track's **P** button (Ctrl+Shift+P) pins it at the top while the rest scroll; **Special Paste**, Ctrl+Shift+V, pastes several copies with a gap, optionally merging with what is underneath), five zoom presets
  (click recalls, Shift+click stores), zoom out/in, waveform height, track height, tools (smart, zoom, trim, selector, grabber, scrub and pencil). **Row 2:** transport, scroll-with-playhead, **+ / - / Dup track buttons**, add marker,
  Edit / Mix / Float mix, tempo. **Right:** main counter in green, sub counter, start / end / length, MIDI In light (flashes on keyboard
  messages) and MIDI Out light, grid value and nudge value with nudge buttons.
- **Overview strip:** the whole session as coloured lines per track; the lighter box is what the Edit window shows; drag in it to scroll.
- **Left list:** TRACKS (click to select, dot to hide or show) and GROUPS. A group links mute, solo, record-arm and fader moves
  across its members; `<ALL>` is a switch for all tracks. Markers are saved with the session; groups and hidden tracks are kept only while the app runs (not in the session file yet).
- **Rulers:** minutes:seconds, bars|beats, and markers (double-click the marker ruler or use the flag button to add one).
- **Track headers:** colour bar, name, record-arm, input monitor (I: click cycles Auto, Input, Off), solo, mute, waveform toggle, automation
  read/off, input and output boxes, vol and pan fields. Clips show a name bar, a clip-gain tag and fades.
- **Mix:** a full window, or **Float mix** to put it over the Edit window; strips have a colour band, inserts, sends, I/O, automation
  mode, pan knob, fader with LED meters, and the name.
- **Bottom tabs:** **Piano Roll**, **Score**, **Clips**, **Sampler** and **Immersive** (ours), plus **Clip FX**: an offline window that processes the selected clip into a new audio file (the original file is kept): Normalize, Reverse, Invert polarity, Gain, time and pitch (Elastic Audio: stretch to a length, fit a clip recorded at a given tempo to the project tempo, shift pitch), and the Wezt EQ, Compressor, Limiter and Stereo Width with sliders for every parameter, a 5-second Preview, and Apply to the clip or to every clip on the track. The clip gain line (drawn with the Pencil tool) is shown on the clip.

## Drawing plug-in automation

In Plugin Parameters, click a parameter's dot to show its graph. Click an empty spot to add a point, drag a point to move
it (it stays between its neighbours), right-click a point to delete it. Dragging is one undo step. Plug-ins without
automation support show a note instead.

## MIDI keyboard

The Piano Roll toolbar has a MIDI keyboard chooser. The first keyboard found is opened by itself; choose "none" to
release it. Notes play the selected part's instrument; the sustain pedal, pitch bend and mod wheel go to it too.

## Undo for plug-in automation

Recording automation in the Plugin Parameters window, thinning what was recorded when the song stops, and clearing a lane
are all undo steps. One recording pass is one step (they share a merge key), so a single Undo removes the whole pass.

## Start-up intro and Settings

When Wezt starts it plays a short opening, in the manner of a studio logo. In a dark theatre the logo (the project owner's logo, a solid
slab with real thickness and rounded edges) comes out of the distance spinning in 3D, lands with a flash and a travelling band of light,
holds while the reflections slide across it, then spins back down to a point of light that flares as the studio opens. Everything is
drawn live on the GPU by shaders (`src/ui/intro_gl.cpp`): the logo is ray-marched from its outline as a signed distance field, lit by a
procedural photo studio (soft boxes, strip lights, a warm back light) so polished black lacquer with gold edges, or all-gold, reflects
its surroundings; a polished black floor mirrors it; two spotlights cut through drifting haze with floating dust; then bloom,
horizontal lens streaks, god rays, a little colour fringing, film grain and a 2.39:1 wide-screen frame. The sound is synthesized in code and follows the picture: a swelling drone with low pulses that speed up, a rush of air that sweeps across the speakers on every half turn of the logo, a glassy sweep each time the band of light crosses it, a sub boom and a ringing steel bell on the landing, a falling whoosh, a shimmer that climbs as the logo shrinks to a point, and four quick strikes of inharmonic "steel" partials with a scrape for the metal clash; it uses no recordings. Click or press any key to skip it.

It needs OpenGL 3.3 (the app asks for it, and falls back to a 3.0 context otherwise). If the graphics driver cannot run it, or a shader does
not compile, Wezt uses the earlier plain 2D version of the intro instead (`src/ui/intro.cpp`) and prints why on the console.

**File > Settings...** has:

- a switch to turn the intro off (saved; Wezt then opens straight to the studio),
- the logo's look: polished black with a gold rim (default) or polished gold,
- the intro sound: the built-in one, or **your own WAV or MP3** (the first 30 s are used). "Choose a file..." opens a small file
  browser inside the window; the file is checked before it is accepted and the result (length, rate, or the reason it was
  refused) is shown. A custom file replaces the whole built-in sound, and keeps playing into the studio if it is longer than the animation,
- "Play the sound" and "Watch the intro again" to try it.

Settings are kept in a small text file: `%APPDATA%\Wezt\settings.txt` (Windows), `~/Library/Application Support/Wezt/settings.txt`
(macOS), `~/.config/wezt/settings.txt` (Linux). `WEZT_CONFIG_DIR` overrides the folder.

What is tested: the settings file, WAV and MP3 loading (a real MP3 is decoded and its pitch checked), the synthesized sound (energy
build-up, impact, the clash at the opening, silent start and end), the logo picture, and the Settings window's save logic; the
animation of the 2D fallback is rendered headless (`wezt_ui_snapshot out.ppm intro3.9`), and the distance-field maths of the logo has a unit test. The GL intro was compiled and
rendered frame by frame only through Mesa's *software* OpenGL (Linux, `wezt_intro_gl_snapshot out_prefix black 3.9 4.6`), so the picture is
checked but its speed is not. On a slow card the intro lowers its own internal resolution (down to 640 px wide) when it runs below about 40 fps; the logic is checked with an artificially slow render loop on the software renderer. **Not tested:** the GL intro on real GPUs, on Windows or macOS drivers, the animation and sound on a real screen and real
speakers, and that the visuals and the sound line up on a given machine (the picture runs on the frame clock, the sound on the
device clock).
Playback goes through the system's default output; with no audio backend (e.g. Linux builds) the intro is silent.
MP3 decoding uses minimp3 (CC0, `third_party/minimp3`). Other formats (OGG, FLAC, AAC) are not read.
- **Mixer meters:** the Meters box at the top of the Mix window picks Peak, VU or K-20 / K-14 / K-12 (and for VU, where 0 VU sits). VU and K meters show a white line at 0, with a peak line on the K scales, and the reading beside the fader value.
- **Routing Folders:** the FOLDERS button (or Extensions > Routing Folders) opens a window to tick tracks and make a folder, then set its fader and mute, add or remove the selected track, open or close it, or dissolve it. A closed folder folds its tracks out of the timeline. Every track header also carries a small two-channel meter on its right edge that follows the Meters choice in the Mix window (peak, VU, K-20, K-14, K-12).
- **Trimmer variants:** the box beside the tool buttons switches the Trimmer between Standard, Time (stretch the audio to the new edge) and Loop (repeat the clip when you drag the edge outward). Time and Loop take effect when you let go of the mouse.
- **Workspace:** Extensions > Workspace lists every audio file in your sound folders, partner folders and this project with its length, rate and channels. Type words to search and things like `len>2`, `rate=48000`, `mono` or `stereo` to filter; click a column to sort; Preview plays the file alone; double-click puts it on the selected track at the playhead.
- **Pitch Editor** (a full walkthrough is in [PITCH_EDITOR.md](PITCH_EDITOR.md)): right-click a clip > Edit pitch of notes..., or Extensions > Pitch Editor. Select one clip with a single voice or instrument, press Analyze, and every note is listed with its pitch. Above the list is a note view: drag a note up or down to change its pitch, sideways to move it in time (hold Shift to snap pitch to semitones); the grey outline marks where it was. The rows of the chosen key are shaded (the tonic brighter). *Undo edit* / *Redo edit* step through your note edits before Apply; while this window has focus Ctrl+Z, Ctrl+Shift+Z (or Ctrl+Y) do the same, and Delete or *Reset note* clears the selected note's edits. A strip below it shows each note's level as a bar: drag a bar up or down, double-click to reset. Per note: *Pitch* (semitones), *Straighten* (drift and vibrato), *Level* (dB), *Time* (ms earlier or later) and *Length* (x0.25 to x4, pitch kept). Select a note by clicking it in the view or its number in the list (drag a box on empty space to select several; Shift or Ctrl adds more notes; *Copy edits* / *Paste edits* copy one note's edits onto the selected ones; dragging, level, snap and reset then act on all of them); *Preview* plays the edited clip before anything is written. *Split note* cuts it in half and *Join with next* merges it with the following note, which fixes notes the analysis got wrong. Or use Snap to key / Snap to semitones (with a strength). Apply writes a new file next to the project's audio; the original is kept.
- **Interchange:** Extensions > Interchange exports the arrangement as OpenTimelineIO (all tracks) or the selected track as a CMX3600 EDL (pick 24, 25 or 30 fps), and imports either one as new tracks (Undo removes the whole import). Media is found by its path, then by file name in the project audio folder and your sound and partner folders; clips whose media is not found stay as silent offline clips with their name and place. Effects are not carried; OTIO keeps clip gain and fades for this program (other editors ignore them), EDL keeps neither. Warnings (video tracks, unsupported events, drop frame) are listed under the buttons.
- **Live trim stretch:** in Time trim mode the clip on the timeline is drawn stretched while you drag its edge, with the percentage next to the edge line; Loop trim shades the repeats it will make.
