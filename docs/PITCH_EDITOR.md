# Pitch Editor: a walkthrough

The Pitch Editor changes single notes of a recording of **one voice or instrument playing one note at a time** (a vocal, a bass line, a lead). It does not handle chords or a full mix. Everything runs on this computer; the original audio file is never changed.

## 1. Open it and find the notes
- Select a clip, then right-click it > **Edit pitch of notes...** (or Extensions > Pitch Editor and press **Analyze selected clip**).
- The clip is cut into notes by pitch tracking. Each note appears as a bar in the **note view** (time left to right, pitch bottom to top), over a faint picture of the waveform. Rows of the chosen key are shaded, the tonic brighter.
- If the program split a note in two, or joined two notes, fix it: select the note, then **Split note** (cuts it in half) or **Join with next**.

## 2. Change notes
| To change | Do this |
|---|---|
| Pitch | Drag the bar up or down. Hold **Shift** to snap to whole semitones. Or use the *Pitch (semitones)* slider in the list. |
| Position in time | Drag the bar left or right (or the *Time (ms)* slider). |
| Length | *Length* slider, x0.25 to x4. The pitch stays the same. |
| Level | Drag the bar in the strip below the view, or use the *Level (dB)* slider. Double-click a bar to reset it. |
| Vibrato and drift | *Straighten* slider: 0 keeps the natural pitch movement, 1 flattens it onto the note's centre. |
| Tuning to a key | Choose the **Key** and **minor**, set **strength**, then **Snap to key** (nearest scale note) or **Snap to semitones**. Strength 0.5 goes half way. |

A grey outline in the view marks where an edited note was.

## 3. Work with several notes
- Click a note in the view, or its number in the list (the list scrolls to a note picked in the view).
- **Shift** or **Ctrl** adds or removes a note. Drag a box on empty space to select everything it touches. **Select all** (Ctrl+A) and **Invert selection** are in the button row.
- With several notes selected, dragging, the level bar, **Reset note** and **Snap** act on all of them. Level changes are relative (everyone moves by the same dB). Snap works on the selection only when two or more notes are selected.
- **Copy edits** (Ctrl+C) copies one note's pitch, straighten, level and length edits; **Paste edits** (Ctrl+V) puts them on every selected note. Position is not copied.

## 4. Undo before you commit
- **Undo edit** / **Redo edit** step through your edits (Ctrl+Z, Ctrl+Shift+Z or Ctrl+Y while the window has focus). A drag or slider move is one step, taken when you let go. Snap, reset, split, join and paste are steps too. Up to 200 steps.
- **Reset** clears every edit; **Reset note** (or Delete) clears the selected notes.

## 5. Listen, then apply
- **Preview** plays the edited clip (as mono) on a temporary track. Nothing is changed. Press again to stop.
- **Export edit list** saves a CSV with one row per note: start and end (seconds from the clip start), detected note and Hz, pitch shift, target note, straighten, level in dB, move in ms, length ratio, and whether the note is edited. *Export edited notes only* leaves out untouched notes. The last column, *selection*, lists the saved selections each note belongs to (joined with |). *Import edit list* ignores that column, but *Import selections* recreates the groups on the clip (names the clip already has are kept as they are); Claude does the same with `edits_csv` plus `import_selections: true`. *Import edit list* reads such a file back onto the analyzed notes of a clip (matched by note number; it is one undo step in the editor). If the file's detected pitch or times differ from the analyzed notes (more than 2% in Hz or 50 ms), the edits are still loaded (a shorter list, such as an edited-only export, is normal) but a warning is shown, because the file probably belongs to another clip. Claude can do the same with `edit_pitch_notes` (`edits_csv`) and can read the result first with `preview`; it also reports the same mismatch warnings. An edit can pick notes by number, by time (`from_s`, `to_s`: every note touching that range) and/or by pitch (`min_note`, `max_note`, a name like C5 or a MIDI number, inclusive, on the detected note rounded to a semitone); when several selectors are given, a note must match all of them. `notes` takes a list of numbers and `except` a list to leave out, so "everything except notes 3 and 4" is `{except: [3, 4], semitones: 1}`.
- **Select range** (from s / to s, *add* keeps the current selection; a *to* of 0 means the end of the clip) selects every note touching that time range, the same picking Claude uses.
- **Select pitches** (lowest note / highest note: a name like C5 or Bb3, or a MIDI number; an empty field leaves that end open; *add* keeps the selection) selects every note whose detected pitch, rounded to a semitone, lies in that range. A name it cannot read is reported in the status line and the selection stays as it was.
- **Select matching** applies the time range, the pitch range and the *notes* filter (any / edited only / untouched only) together; the other two select buttons use only their own fields. *Edited* means the note carries any edit (shift, straighten, level, move or length). The same filter exists in Claude's tool as `edited` (true or false), judged at that moment: after a snap and after earlier edits in the same list.
- **Save selection** remembers the selected notes under a name; the saved names appear as small buttons (click to select them, Shift-click to add them to the selection, x to forget). A selection is stored on the clip as the time spans of its notes, so it is saved with the project, survives a new Analyze, and still finds its notes after a split or join (a note is picked when its middle lies inside a saved span). It does not follow later edits that move notes in time, and a selection is not part of undo. Saved selections keep the order you give them (new ones go last): right-click a name to rename it or move it earlier or later. Right-click also offers *Copy to selected clip*, which copies the selection to the clip selected in the edit view, matching notes by place on the timeline (so it fits a double take or a copy of the clip; it is refused when the name is taken there or no note lands inside it). Claude can do that with `copy_pitch_selection`. In the edit view, a clip's right-click menu has *Pitch selections*, listing the groups saved for that clip (with their note counts); each group has *Open in the Pitch Editor* (opens the editor on the clip and selects that group), *Rename* (type the new name in the box first) and *Delete*, so you can manage them without the editor. In the edit view each saved group is also drawn along the bottom of its clip as a thin coloured row of bars (one row per group, in the order of the list, up to six rows), showing where its notes sit; the bars are positioned from the group's saved time spans. Clicking a bar selects its clip and opens that group in the Pitch Editor. Each group has its own colour (one of twelve, wrapping after that), given when it is created and kept in the session file: reordering, renaming or deleting other groups does not change it, and a deleted group's colour is given to the next new one. It is shown next to the group's name in the clip menu and on its button in the Pitch Editor. Groups are drawn on six rows; from the seventh on a group shares a row with an earlier one and is drawn over it where they overlap. You can pick a group's colour (twelve swatches) and untick *Show bar on the clip* in the clip menu or in the Pitch Editor's right-click menu; both are saved with the clip, and a hidden bar keeps its row and cannot be clicked. *Show selection bars* in the clip menu turns every bar off or on at once (a view setting, not saved). Pointing at a bar shows the group's name and note count; clicking it opens the group. Pointing at a saved name outlines its notes in the note view, and the button shows how many notes it holds in the current analysis; the line beside *Save selection* shows how many notes are selected. Claude can use the same names: `{selection: "chorus", semitones: 1}` (`analyze_pitch_notes` lists the names saved on the clip), and can save them with `save_pitch_selection` and rename or reorder them with `organize_pitch_selection` (same selectors as an edit, or `delete: true`); you then find them in the editor.
- **Apply** writes a new audio file and puts it in the clip's place. The original file stays. Apply is one undo step in the project (Edit > Undo).

## Limits to know
- One voice at a time. Shifts beyond about 7 semitones sound less natural.
- A note moved onto another one plays over it; the gap it leaves is silent.
- The result keeps the clip's length; a note stretched past the end is cut off.
- Tested on synthetic tones and by measuring the pitch after editing. It has not been tried on a real voice.
- This is not Melodyne's polyphonic mode and it is not ARA (a proprietary host interface).

### "bars" chip on the track header
A track that has at least one clip with a saved selection shows a small "bars" chip beside its name. It turns all selection bars on or off, the same setting as "Show selection bars" in the clip menu. Tracks without saved selections show no chip. (Only drawn headless so far; never seen on a real screen.)

### Time-stretched clips
Stretching a clip renders a new file, and its saved selections now scale with it (span frames × new length / old length), so the bars and note matching stay on the same notes. Stretches of a few percent leave a small rounding error. Not yet handled: a clip stretched by something that changes timing non-uniformly.

### Per-track selection list
A track with saved selections shows a "sel N" badge on its mixer strip; clicking it opens a list of the track's clips and their groups (colour swatch, name, note count). Clicking a group selects that clip and opens the group in the Pitch Editor. The same list opens by right-clicking the "bars" chip on the track header. Only drawn headless so far; the popups were never seen on a real screen.

### Double-click and the assistant
In the per-track list a click opens a group in the Pitch Editor; a double-click also zooms the edit view to the group's first note (about 300 px wide) and puts the playhead on it. In the Assistant window the "My saved selections" button, or asking "list my saved selections" / "my pitch selections", gives every saved group of every track in words. Not yet seen on a real screen.

### list_pitch_selections and Zoom to this selection
The Claude connector's read-only `list_pitch_selections` (optional `track`) lists every saved group of every track: clip number, name, note count, time range in seconds from the clip start, and whether its bar is hidden. It needs no analysis first. The clip's right-click "Pitch selections" menu has "Zoom to this selection" per group, the same zoom as the double-click in the track list (not seen on a real screen).

### Next / previous selection
Alt+Right and Alt+Left (Edit menu: "Next Pitch Selection", "Previous Pitch Selection") step through the selected track's saved groups in time order by their first note: they select the group's clip, zoom to the note and move the playhead there. At the last or first group the status line says so and nothing moves. Only the command logic is tested; not tried with a real keyboard or screen.

### Wrap around and loop while stepping
Two view settings in the Edit menu (saved with the project): "Selection step wraps around" makes Alt+Right at the last group go to the first (and Alt+Left at the first go to the last); "Selection step sets the loop" also sets the loop-playback region to the whole group (first note start to last note end) each step. Both are off by default. Only the logic is tested, not a real keyboard, loop playback or screen.

### Loop padding
Edit menu → "Selection loop padding" (None, 100, 250, 500, 1000 ms; default None, saved with the project) widens the loop that "Selection step sets the loop" makes: that much lead-in before the group's first note and tail after its last, so the notes are heard in context. The lead-in stops at the start of the timeline. Logic tested only; not heard on real playback.

### Saved with the project
The wrap, loop and padding choices are stored in the session file (`setting key=… value=…` lines, a general small per-project key/value store) and come back when the project is opened. They are written as soon as you change them and kept with the next Save; opening an older project that has none resets them to off. A new, empty project keeps the current choices.

### Step buttons in the transport bar
When the selected track has saved selections, the transport bar shows a "SELECTIONS" pair of buttons, "prev" and "next", next to the zoom buttons. They run the same commands as Alt+Left / Alt+Right (Edit menu), so wrap-around, loop and padding apply. Two small toggles beside them, "wrap" and "loop", switch the wrap-around and loop settings (the same ones as in the Edit menu, saved with the project); a "pad" chooser (None, 100, 250, 500, 1000 ms) sets the loop padding, so the Edit menu is no longer needed for any of the three. Only drawn headless; never clicked on a real screen.

### Selections in the interchange file
`export_timeline` (OpenTimelineIO) writes each clip's saved selections into the clip's `metadata.wezt.selections` (name, colour number, hidden flag and the note spans in frames of the media file, at the metadata's rate), and `import_timeline` / the import menu puts them back on the imported clip in the same order with the same colours. Other tools ignore the metadata, so the file still opens elsewhere (never tried in another editor). Spans convert if the importing project runs at another sample rate. CMX3600 EDL carries them as comment lines (`* WEZT SELECTION: color=… hidden=… spans=a:b,c:d name=…`, frames of the media at the session rate) that other tools skip and this program reads back. Spans are tied to the clip's media file: if the imported clip is trimmed differently by another editor, they still point at the same notes of the media, as they do inside the project.

### Wide vibrato and slides (found with a synthetic voice)
A synthetic sung phrase with vibrato, breath noise, slides into notes and noise bursts between notes showed that the note detector chopped long notes with wide vibrato into many pieces (a ±80-cent vibrato turned 7 notes into 23). A new note now has to stay away from the old pitch on average over the next 220 ms (about one vibrato cycle) before the detector cuts. In a sweep of 216 held notes (vibrato 4.5–7 Hz, 40–100 cents, three start phases, three pitches) the old detector split 153 wrongly and the new one 23; everything up to 80 cents and 6 Hz is clean, the misses are ±100 cents or 6.5–7 Hz at 80+ cents. 

#### Fast runs and slides (second pass)
The first version of that fix merged real notes in fast passages, so the rule changed: a note is cut when, over the next 90 ms, the pitch never comes back near the old note's centre (vibrato does); a note that has already lasted 90 ms must also average out over about one vibrato cycle (220 ms). Separately, a short piece (under 300 ms) that lies between its neighbours' pitches, drifts by more than 0.8 semitone and starts near the previous pitch or ends near the next one counts as the slide into the next note and is joined to it. Measured on synthetic voices: a sung phrase with ±80-cent vibrato and 250 ms slides gives the 7 notes that were sung (23 before the first fix); a run of eight notes at 150 ms or longer, with or without vibrato, comes out as eight in all but one slide-plus-vibrato case; the held-vibrato sweep (216 notes, vibrato starting at full depth on the first frame, which is the hardest case) splits 17 wrongly (153 originally). Still wrong: notes of 100 ms or less with a slide into them (4 to 6 notes found of 8), a 200 ms note with a 120 ms slide, and a 250 ms slide combined with 50-cent vibrato (12 notes of 8). This is still a synthetic voice, not a recording of a person.

### Consonants (synthetic check)
A synthetic four-syllable phrase with a hiss before each vowel (150 ms high-passed noise), a breathy onset (60 ms, noise fading into the voice) and a plosive burst after it gave four notes at the right pitches; the notes began 30–70 ms after the vowel started (the breathy part is left out of the note, and with a voiced fricative mixed into the first 120 ms the start moves about 70 ms later). After +3 and −2 semitone edits on two notes, the hiss and plosive segments came out sample-for-sample unchanged, the edited notes landed on 67.07 and 65.04 (target 67 and 65) and no click appeared at the note edges. No weakness found here, so no code changed; the test only pins that behaviour (one note, hiss untouched). Not covered: real fricatives that carry pitch (z, v), nasal consonants, or a hiss that runs straight into the vowel with no change in level.

#### Very fast notes (third pass)
Eight 100 ms notes in a row (steps of 1 to 3 semitones, returning to an earlier pitch) used to come out as six: the check that a swing "returns to the old centre" and the 220 ms average both pooled the following notes and took a real note for a vibrato crest. A stretch of eight frames (about 85 ms) that stays within 10 cents is now taken as a held pitch and cut at once. The sweep results above did not change (held-vibrato sweep 17 of 216 wrong; eight-note runs wrong in 5 of 28 combinations, down from 11 with the original detector). Still wrong: a 100 ms note with a 40 ms slide into it, a 200 ms note with a 120 ms slide, and a 250 ms slide with 50-cent vibrato. A real voice will differ.

### Voiced consonants (synthetic check)
A nasal (m/n, quiet low-passed voice) at the same pitch as the vowel is taken into the note, so a shift moves it with the vowel; between two vowels it stays one note (+2 semitones came out as 64.05 for a 62). A voiced fricative (z/v: voice plus hiss) used to be lost by the pitch tracker: the note started about 100 ms after the voicing, and between two vowels it split in two. Now, after the notes are found, the detector looks for a voice at the note's pitch (normalised correlation one period apart on the signal low-passed at about 1.2 kHz, which a hiss, a breath or a plosive does not show): a stretch of up to 250 ms just before or after a note that is voiced at that pitch is added to the note, and two notes of the same pitch (within 0.6 semitone) with a mostly voiced gap of up to 250 ms between them become one. In the synthetic phrases the z-type note now starts at the voicing (0.096 s for a voicing at 0.100 s) and vowel–z–vowel is one note at 62.00; real silence between two same-pitch notes still gives two; the hiss before a vowel, the plosive bursts and the held-vibrato and fast-run sweeps came out as before. Not covered: a voiced consonant at a different pitch from the vowel (a real glide into it), and a hiss so loud that nothing periodic shows under it.

#### Slides with vibrato (tried, not solved)
I tried to join the short pieces that a 100–250 ms slide leaves, using the least-squares slope of the piece's pitch (a ramp toward the next note, in both halves of the piece, with vibrato swinging both ways instead). It did not fix the 250 ms slide with 50-cent vibrato (still 12 notes where 8 were played) and it made real notes that begin with a 40 ms slide merge into their neighbours (150 and 200 ms notes: 7 found of 8), so the change was dropped. The same cases remain wrong as before: 100 ms notes with a 40 ms slide (4–5 found of 8), a 200 ms note with a 120 ms slide (7), and a 250 ms slide with 50-cent vibrato (12). A better approach would need the slide's start and end taken from the amplitude and spectrum, not the pitch track alone; untested.

## A 30-second synthetic song (end-to-end check)

A scratch harness built a 30 s multi-phrase vocal (about 30 sung notes with vibrato, slides, sibilants, breathy onsets and voiced consonants), then ran detect, snap to C major, apply, re-detect and a CSV round trip.

- **Found and fixed: edited notes came out sharp.** The PSOLA marks stored the pitch period as a whole number of samples, so a shifted high note drifted up to about 19 cents sharp. Marks now keep the exact period. After the fix the snapped song sits on the scale notes within 0.9 cents on average (largest 2.7). A regression test edits 587–880 Hz notes up two semitones and checks the result within 6 cents.
- Render time for 30 s was about 0.8 s. Length, peak level and all samples outside edited notes were unchanged; the CSV round trip kept every note.
- **Found and fixed (second pass): same-pitch notes sung back to back.** The pitch track never leaves the note, so the detector joined them. A note is now split where the voice nearly stops: at least two 5 ms blocks more than 20 dB below the loudest level within 80 ms on both sides, with both halves at least 70 ms. The same deep drop also stops the "voiced consonant" bridge from re-joining two notes of nearly the same pitch. A short piece left before a note of nearly the same pitch is taken as that note's slide-in. An earlier version with a shallower threshold (10 dB) cut held notes in two, so it was dropped.
- Over 7 random songs (about 210 sung notes), 6 now come out exactly right. Two limits remain: notes separated by under about 10 ms (the drop is too short to see), and a sung note that starts with a long slide can still be cut in two (seed 7).
- The held-vibrato sweep (17 of 216 wrong), the fast-run sweep (5 of 28 wrong), the sung phrase and the voiced-consonant cases are unchanged by this.
- Tested only on synthetic voices.

## Slides, third pass (loudness as a second cue)

- A short piece between two notes is joined to the next note as a slide when it drifts more than 0.8 semitones, as before. It now also joins when the drift is smaller (over 0.5 semitones) but steady: the pitch only moves one way across the piece, as in a glide, where vibrato turns back.
- The steady case is refused when the loudness dips inside the piece or at its end (a dip of more than 6 dB below the level 20–40 ms away on both sides, not counting the fade-in of the piece itself). A dip means a new note begins there. Without this check the looser rule merged real notes in the fast-run sweep.
- Seed 7 of the song check (a note that starts with a 100 ms glide after a short silence) is now one note. A regression test covers it.
- The sweeps are otherwise unchanged: held vibrato 17 of 216 wrong; fast runs still 5 of 28 off (100/40/0 gives 4, 100/40/50 gives 5, 200/120/0 gives 7, 200/120/50 gives 6, 500/250/50 gives 12). In the 200/120/50 case the slide into the second note now joins it correctly, but the three notes after it (62, 64, 62) are still one note, so the count is 6 instead of 8. 
- Not solved: the spectrum was not used. Loudness separated the cases the tests have; whether the spectrum adds anything on real voices is untested. Synthetic voices only.

## Short gaps and legato pairs (fourth pass)

- The loudness-drop split now also fires on a drop that is narrower or shallower than before: any block more than 16 dB below the louder side (within 80 ms), where the stretch under 8 dB below lasts at least 10 ms. This catches notes only a few milliseconds apart and legato pairs whose only mark is a short dip (song seeds 3 and 14).
- Over 35 random 30-second songs (about 1,100 sung notes) every sung note is now detected as exactly one note. Held vibrato (17 of 216 wrong) and fast runs (5 of 28 off) are unchanged.
- Limit: two notes of different pitch with no drop in loudness at all (true legato with a pitch step under 0.7 semitones) still cannot be told from one note with a small pitch change. The waveform-shape cue was not needed on these songs and was not built. Synthetic voices only.

## Harder songs (fifth pass)

The song harness has a hard mode: breathier singing, notes of 120–220 ms sung again at the same pitch after a 12–40 ms gap, and vibrato that changes in rate (4.3–7.3 Hz) and depth (up to ±1.2 semitones) within a note.

- **Found and fixed: the last swing of a wide vibrato became its own note.** A piece of under 105 ms at the start or end of a note, within a semitone of that note and with no drop in loudness between them, is now taken as part of the note. This also took the held-vibrato sweep from 17 wrong to 0 of 216.
- **Found and fixed: notes with only a modest dip between them were joined.** The step that joins notes across a voiced consonant now also refuses to join across a drop of more than 16 dB (it was 20 dB).
- Over 45 normal and 45 hard random songs (about 3,300 sung notes) every sung note comes out as one note except one: seed 31 of the hard songs, where a note begins with a glide that follows the previous note's vibrato swing, and the first 96 ms are cut off as a note of their own.
- Fast runs are unchanged (5 of 28 off). A looser dip threshold (13 dB) fixed 2 of those but cut held notes in two elsewhere, so it was not kept.
- Synthetic voices only.

## Even harder songs (sixth pass)

The song harness has a third mode: phrases at very different levels (down to 14 dB quieter), a swell inside each note, plosive bursts before some notes, room noise with 50 Hz hum, and a light reverb.

- **Found and fixed: room noise hid the drop between two notes of the same pitch in quiet passages**, so they were joined. Dips are now measured above the noise floor (the quietest tenth of the clip, never counted as more than 28 dB below the loud parts).
- **Found and fixed: the check that stops the voiced-consonant bridge from joining across a drop only looked inside the gap.** When a note ends just after the drop, the lowest point lies inside the note's edge; the check now includes 15 ms on each side.
- Over 150 random songs of this kind (about 5,500 sung notes) 3 have a problem, down from 18: a sung note that begins with a very large fast glide (3.4 semitones in 70 ms) leaves a fragment; a pair 0.4 semitone apart with only a 10 dB dip is joined; and one quiet note is missed. Over 60 normal and 60 hard songs only the known hard seed 31 remains.
- **Tracker limit found:** a very quiet phrase (14 dB below the others) with breathy noise at about the same level as the note is not tracked at all, so notes there are missed. That is not a detector fault; I did not change the pitch tracker. An attempt to fall back to a looser periodicity test for frames of fast wide vibrato made the fast-run sweep worse and was dropped.
- Synthetic voices only.

## Fast slides, fourth pass (loudness at the cut)

- **Cause of most fast-run failures:** in a quick legato run the glide into each note sweeps back through the pitch of earlier notes. The vibrato test ("the pitch comes back near the old centre within 90 ms, so this is a swing, not a new note") read that as a vibrato and refused the cut.
- **Fix:** a cut is no longer refused as vibrato when the loudness dips within 30 ms of it (below 40% of the level on both sides, not counting the fade right at the point). A vibrato turning point has no dip; a change of note, even a legato one, usually does.
- Fast runs: 5 of 28 off before, now 2 (200/120/0 gives 7, 500/250/50 gives 12). The 100/40 cases (4 and 5 of 8) are now 8 and 8, and 200/120/50 is 8. Held vibrato stays at 0 of 216 wrong; the sung phrase, the voiced-consonant cases and 90 song seeds (normal, hard, hardest) are unchanged. A regression test covers the 100 ms / 40 ms case.
- **Still not solved:** 200/120/0 (the pitch is continuous across the boundary, so there is no step to see: a plateau followed by a ramp) and 500/250/50 (a 250 ms glide hidden by 50-cent vibrato: vibrato turns back, so the glide cannot be told from vibrato). A rule that splits at a shallower dip when the pitch steps across it did not fix the first and over-split the second, so it was dropped. Harmonic shape was not used.
- Synthetic voices only.

## Plateau then ramp (fifth pass on slides)

- **New cut rule:** a shallower loudness drop (to 40% of the level, at a local minimum) now also splits a note when the pitch is flat on one side (under 0.15 semitone over 80 ms) and moving on the other (0.3 to 5 semitones, a glide). That is a held note followed by a glide into the next one. Vibrato is never flat for 80 ms at this tolerance, and a range above 5 semitones is a tracking jump (octave error), not a glide; the first version without that limit cut a held 2-second note three times in the MCP test melody.
- After such a split, a short piece (under 120 ms) whose pitch moves toward the next note and is up to 2.5 semitones from it is joined to that note as its slide-in.
- Fast runs: 200/120/0 now gives 8; only 500/250/50 is still off (12). Held vibrato stays at 0 of 216 wrong; 42 more song seeds (normal, hard, hardest) show no new problems. Regression test added (200 ms notes, 120 ms glides).
- Still not solved: a 250 ms glide under 50-cent vibrato. Harmonic shape was not used; loudness and pitch were enough for the other cases.
- Synthetic voices only.

## Glide under vibrato (sixth pass on slides)

- **Method:** when a short piece between two notes drifts less than 0.8 semitone by the plain first-third / last-third test, its pitch track is now fitted with a straight line plus a sine wave (rate tried from 4.5 to 7.5 Hz in 0.25 Hz steps, smallest error wins). The drift of the fitted line, with the vibrato taken out, counts if it is over 0.8 semitone in the direction of the next note. The piece must be at least 0.12 s and 10 frames long, and the same loudness check applies (no dip inside it).
- **Result:** the last failing fast-run case (500 ms notes, 250 ms glides, 50-cent vibrato: 12 notes) now gives 8, so all 28 fast-run cases give the right count (11 of 28 at the start of this work, 5 at the start of the slide passes). Held vibrato stays at 0 of 216 wrong, the sung phrase and voiced-consonant cases are unchanged, and 57 song seeds show no new problem (hardest-mode seed 100 still joins two notes 0.4 semitone apart with a 10 dB dip). A regression test covers the 500/250/50 case.
- **Limits:** a piece shorter than 0.12 s, or a vibrato slower than 4.5 Hz or faster than 7.5 Hz, is not fitted. Synthetic voices only, with a steady vibrato rate; real singing changes its vibrato rate and depth within a note, which this fit has not been tried on beyond the hard song mode.

## Real-voice readiness check (worst-case songs)

The song harness has a fourth mode meant to look like a difficult real singer: everything in the hardest mode plus a vibrato rate that wanders within a note, pitch jitter (about 10 cents), a slow pitch drift (up to 0.6 semitone over a second), loudness wobble (15–40%, 3–8 Hz), breath noise at least 11 dB below the note and a range of C3–G5.

- **Result over 80 random 30-second songs (3,039 sung notes):** every note is found (0 missed), 2 pairs of notes are joined, and 10 notes have a short piece (80–110 ms, 1.0–1.7 semitones off) cut from one end. The mean pitch error of detected notes is 5–8 cents per song, the worst note 27 cents.
- **Found and fixed:** the shallow-dip rule added for plateau-then-ramp slides cut held notes at a loudness wobble whose pitch happened to drift afterwards (25 notes in 80 songs). It now needs a dip to 30% of the level or less (it was 40%); the fast runs have dips of about 20%.
- **Tried and dropped:** accepting edge pieces up to 1.7 semitones off (instead of 1.0) would remove most of the 10 remaining cuts, but it joins real short notes in the fast-run tests (100/40/50 gives 7, 200/120/50 gives 6).
- **Where it breaks (not fixed):** (1) with breath noise as loud as the note (about 3 dB below at its peak) the tracker returns a pitch on only some frames and 16% of the notes, all of them the short ones (under 200 ms), are missed; (2) notes above about G5 (830 Hz) are tracked an octave low; (3) a pair of notes 0.4 semitone apart with only a shallow dip stays joined.
- Everything here is a synthetic voice. Only a real recording can show whether these settings are right for a real singer.
