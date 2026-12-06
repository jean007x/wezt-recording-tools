#pragma once
// Note-level pitch editing of a monophonic recording (one voice or instrument, one note at a time), in the spirit of Melodyne's main
// modes but much simpler: the recording is cut into notes by pitch tracking, and each note can be moved up or down (any number of semitones,
// fractions allowed), straightened (its pitch drift and vibrato pulled toward the note's centre), made louder or quieter, moved earlier or later in time, made longer or shorter, or left alone. Pitch is moved with
// PSOLA, so a voice keeps its formants. Everything stays on this computer.
// Limits: one voice at a time (no chords), shifts of about +-7 semitones sound natural, and a note moved onto another one simply plays over it; the gap a moved or stretched note leaves is silent.
// This is not ARA (a proprietary host interface) and it does not match Melodyne's polyphonic or per-partial editing.
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "engine/audio_buffer.h"
#include "music/theory.h"

namespace wezt::music {

using NoteSpan = std::pair<std::int64_t, std::int64_t>;   // first and last frame of a note (see spansOfNotes)

struct PitchNote {
  std::size_t start = 0, end = 0;   // frames in the recording, [start, end)
  double midi = 0;                  // detected pitch (fractional MIDI note number; 69 = A4 = 440 Hz)
  double hz = 0;                    // the same in Hz (the median over the note)
  double shift = 0;                 // edit: semitones to move the note (fractions allowed)
  double straighten = 0;            // edit: 0 keeps the natural drift and vibrato, 1 flattens it onto the note's centre
  double gainDb = 0;                // edit: level change of the note, in dB
  long long moveFrames = 0;         // edit: move the note earlier (negative) or later in the recording, in frames
  double lengthRatio = 1.0;         // edit: 1 keeps the length; 2 makes the note twice as long (0.25 to 4), pitch unchanged
  double targetMidi() const { return midi + shift; }
};

// Cuts a recording into notes. A note ends at silence or when the pitch moves more than about 70 cents from the note's centre for a while.
std::vector<PitchNote> detectPitchNotes(const AudioBuffer& audio, double sampleRate, double minNoteMs = 70.0);

// Cuts note `i` in two at `atFrame` (inside the note, not within about 20 ms of its ends) and measures the pitch of each half again. Both halves
// start with no edits. Returns false when the cut is not allowed.
bool splitPitchNote(std::vector<PitchNote>& notes, std::size_t i, std::size_t atFrame, const AudioBuffer& audio, double sampleRate);
// Joins note `i` with the next one (the gap between them becomes part of the note) and measures the pitch again. The result has no edits.
bool mergePitchNotes(std::vector<PitchNote>& notes, std::size_t i, const AudioBuffer& audio, double sampleRate);

// True when the MIDI note number belongs to the key's scale (any octave).
bool pitchInKey(const Key& key, int midiNote);

// Sets each note's shift so it lands on the nearest note of the key (strength 1) or part of the way there (0..1).
void snapPitchNotes(std::vector<PitchNote>& notes, const Key& key, double strength = 1.0);
// Sets each note's shift so it lands on the nearest semitone (chromatic), strength as above.
void snapPitchNotesChromatic(std::vector<PitchNote>& notes, double strength = 1.0);

// The recording with every edited note re-pitched; untouched notes and everything between notes are left exactly as they were. Same length
// and channel count. `notes` must come from detectPitchNotes on this recording (their positions are used as given).
AudioBuffer applyPitchNotes(const AudioBuffer& audio, double sampleRate, const std::vector<PitchNote>& notes);

// The edit list as CSV text, one row per note (times in seconds from the clip start): detected note and Hz, the pitch shift, the target
// note name, straighten, level in dB, move in ms, length ratio and whether the note is edited at all. onlyEdited leaves out untouched notes.
// `selections` (optional, one text per note, see selectionLabels) fills the last column, "selection": the saved selections the note belongs to.
std::string pitchEditsToCsv(const std::vector<PitchNote>& notes, double sampleRate, bool onlyEdited = false, const std::vector<std::string>* selections = nullptr);
// Reads the "selection" column of an edit list back into selections, one per name in order of first appearance: each note listed under a name becomes a span
// of the analyzed note with the same number (its place plus shiftFrames). Rows that name no selection, or a note that does not exist, add nothing.
std::vector<std::pair<std::string, std::vector<NoteSpan>>> selectionsFromCsv(const std::string& csv, const std::vector<PitchNote>& notes, std::int64_t shiftFrames = 0);
// For each note, the names of the saved selections (in the given order) whose spans hold it, joined with "|". Names are cleaned for CSV (commas, quotes and line breaks become spaces).
std::vector<std::string> selectionLabels(const std::vector<PitchNote>& notes, const std::vector<std::pair<std::string, std::vector<NoteSpan>>>& sets, std::int64_t shiftFrames = 0);

// Reads an edit list written by pitchEditsToCsv back onto already analyzed notes (matched by the note number in the first column). Takes shift,
// straighten, level, move and length; rows missing from the file leave their note alone. Returns false with a message when the text is not an
// edit list, a number is bad, or a note number does not exist; the notes are then unchanged. Values are limited like the editor limits them.
// warnings (optional) gets one line per mismatch between the file's detected Hz / times and the analyzed notes (more than 2% in Hz, or 50 ms in
// start or end); a shorter list is fine (edited-only exports): the edits are still applied, but the file probably belongs to another clip.
bool pitchEditsFromCsv(const std::string& csv, double sampleRate, std::vector<PitchNote>& notes, std::string* err = nullptr, std::vector<std::string>* warnings = nullptr);

// Picking notes the way the Claude tools do. Times are seconds from the clip start; a note is picked when it touches [fromS, toS] (either end
// may be left open with +-infinity). Pitch is the detected note rounded to a semitone, picked when it lies in [loMidi, hiMidi] inclusive.
std::vector<std::size_t> notesInTimeRange(const std::vector<PitchNote>& notes, double sampleRate, double fromS, double toS);
std::vector<std::size_t> notesInPitchRange(const std::vector<PitchNote>& notes, double loMidi, double hiMidi);
// Saved selections as time spans, so they survive a new analysis, a split or a join. spans(...) gives the first and last frame of the chosen notes
// (their detected place, plus `shiftFrames`); notesInSpans picks every note whose middle, plus `shiftFrames`, lies inside any span. Pass the clip offset to both.
std::vector<NoteSpan> spansOfNotes(const std::vector<PitchNote>& notes, const std::vector<std::size_t>& chosen, std::int64_t shiftFrames = 0);
std::vector<std::size_t> notesInSpans(const std::vector<PitchNote>& notes, const std::vector<NoteSpan>& spans, std::int64_t shiftFrames = 0);
// True when the note carries any edit (pitch shift, straighten, level, move or length).
bool isNoteEdited(const PitchNote& n);
// The edited (or, with false, the untouched) notes.
std::vector<std::size_t> notesByEditState(const std::vector<PitchNote>& notes, bool edited);
// "C5", "c#4", "Bb3" or a MIDI number such as "72" (C4 = 60). False when the text is neither.
bool parseNoteName(const std::string& text, double& midi);

}  // namespace wezt::music
