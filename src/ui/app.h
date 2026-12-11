#pragma once
// The Wezt user interface (Dear ImGui). Everything here is toolkit-neutral except the draw calls:
// the app builds one frame of widgets in App::frame(); a thin backend (GLFW + OpenGL, or the CPU
// rasteriser used for screenshots) turns the draw data into pixels. The UI is immediate-mode, so it
// keeps no widget tree in memory and sleeps when nothing moves.
#include <algorithm>
#include <array>
#include <future>
#include "music/separation.h"
#include <map>
#include <set>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "ai/assistant.h"
#include "audio/audio_device.h"
#include "edit/batch_rename.h"
#include "edit/clip_tools.h"
#include "edit/piano_roll.h"
#include "agent/plugin_agent.h"
#include "edit/undo.h"
#include "midi/midi_input.h"
#include "music/midi_edit.h"
#include "session/midi_player.h"
#include "music/midi.h"
#include "audio/audio_device.h"
#include "engine/engine.h"
#include "immersive/adm.h"
#include "immersive/layout.h"
#include "immersive/loudness.h"
#include "immersive/renderer.h"
#include "instruments/sampler.h"
#include "plugins/plugin_library.h"
#include "session/session.h"
#include "ui/commands.h"
#include "ui/intro_sound.h"
#include "dsp/elastic.h"
#include "immersive/headfit.h"
#include "library/connectors.h"
#include "io/interchange.h"
#include "music/note_edit.h"
#include "library/workspace.h"
#include "util/prefs.h"

namespace wezt::ui {

enum class Tool { Zoomer, Trimmer, Selector, Grabber, Scrubber, Pencil, Smart };
// The Trimmer's variants: Standard moves the clip's edge, Time stretches or squeezes the audio to fit the new edge (the audio keeps its pitch),
// Loop repeats the clip's content to fill the space when the edge is dragged outward.
enum class TrimMode { Standard, Time, Loop };
enum class EditMode { Shuffle, Slip, Spot, Grid };
enum class MainView { Edit, Mix };

// Min/max pairs per 256-frame bucket, so a waveform of any zoom is drawn from a few KB.
struct PeakCache {
  static constexpr std::size_t kBucket = 256;
  std::vector<float> lo, hi;     // channel 0
  std::vector<float> lo2, hi2;   // channel 1 of a stereo file (empty for mono)
};

struct ObjectPos { float x = 0.f, y = 1.f, z = 0.f, size = 0.f; };
inline constexpr float kGridBeats[5] = {1.f, 0.5f, 0.25f, 0.125f, 4.f};
inline constexpr const char* kGridNames[5] = {"1/4 note", "1/8 note", "1/16 note", "1/32 note", "1 bar"};
inline constexpr double kNudgeMs[5] = {1.0, 10.0, 100.0, 1000.0, 5000.0};
inline constexpr const char* kNudgeNames[5] = {"1 ms", "10 ms", "100 ms", "1 sec", "5 sec"};
struct Marker { std::int64_t frame = 0; std::string name; };
// A track group: while it is active, mute / solo / record-arm / fader moves on one member apply to all.
struct TrackGroup { char letter = 'a'; std::string name; std::vector<session::TrackId> members; bool active = true; };

// What the program around the app provides so a plug-in can have its own window: the app asks for a native window (it never touches the windowing
// system itself), puts the plug-in's editor inside it, and asks about it each frame.
struct EditorHost {
  virtual ~EditorHost() = default;
  virtual int open(const std::string& title, int width, int height, void** nativeParent) = 0;   // returns a window id (>= 0), or -1
  virtual void resize(int id, int width, int height) = 0;
  virtual bool wasClosed(int id) = 0;     // the user closed it
  virtual void close(int id) = 0;
};

class App {
 public:
  App();
  ~App();
  App(const App&) = delete;
  App& operator=(const App&) = delete;

  // Opens the platform audio device and starts it. False with a message when there is none.
  bool startAudio(std::string* message);
  void stopAudio();
  // Builds a small example session (tones, a sampler) so a first launch has something to show.
  void loadDemo();

  void frame();                      // call once per ImGui frame, between NewFrame() and Render()
  bool animating() const;            // true while something moves (playing, meters, dragging)
  bool wantsQuit() const { return quit_; }
  // ---- settings (File > Settings...) ----
  const Prefs& prefs() const { return prefs_; }
  void showSettings(bool on) { showSettings_ = on; }
  bool takeIntroReplay() { const bool r = introReplay_; introReplay_ = false; return r; }   // the window asked to play the intro again
  bool setIntroSound(const std::string& path, std::string* message);   // "" = built-in; checks the file can be read, then saves
  void setIntroEnabled(bool on);
  void setIntroLogoBlack(bool black);
  static void loadFonts(float scale = 1.f);   // embedded Roboto Medium; call before the first frame
  static void rescaleUi(float scale);   // fonts and spacing for a new display density (the window moved to another monitor); call between frames, then let the renderer rebuild its font picture
  static void applyTheme();          // colours and spacing; call once after the ImGui context exists
  void setStatus(const std::string& s) { status_ = s; }

  void execute(Command c);
  // Test and snapshot access
  void setView(MainView v) { view_ = v; }
  void showSampler(bool on) { showSampler_ = on; }
  void showImmersive(bool on) { showImmersive_ = on; }
  session::Session& session() { return *session_; }
  // The agent-facing plugin control (the same service the MCP tools use), bound to the current session.
  agent::PluginAgent& pluginAgent();
  Engine& engine() { return *engine_; }
  Keymap& keymap() { return keymap_; }
  const std::string& status() const { return status_; }
  void setTool(Tool t) { tool_ = t; }
  void setEditMode(EditMode m) { mode_ = m; }
  Tool tool() const { return tool_; }
  EditMode editMode() const { return mode_; }
  MainView view() const { return view_; }
  session::TrackId selectedTrack() const { return selTrack_; }
  void selectTrack(session::TrackId t) { selTrack_ = t; }
  void setTrackLevel(int level) { trackLevel_ = std::clamp(level, 0, 2); }   // track height: 0 small, 1 medium, 2 large
  // Clip selection (for the edit commands)
  void selectClip(session::TrackId t, int clipId) { selTrack_ = t; selClip_ = clipId; }
  void setRange(std::int64_t a, std::int64_t b) { selStart_ = a; selEnd_ = b; }
  // Where the track lanes were drawn last frame (for tests that drive the timeline with the mouse).
  void showClipFx(bool on) { showClipFx_ = on; }
  void showBigCounter(bool on) { showBigCounter_ = on; }
  struct TimelineGeometry { float x0 = 0, lanesTop = 0, laneH = 0, framesPerPixel = 1; double scroll = 0; int firstRow = 0; };
  const TimelineGeometry& timelineGeometry() const { return geo_; }
  std::int64_t selectionStart() const { return selStart_; }
  std::int64_t selectionEnd() const { return selEnd_; }
  instruments::Sampler* samplerOn(session::TrackId t);
  // One mono object channel per track, with its position, into an ADM BWF file (renders each track alone).
  bool exportAdm(const std::string& path, std::string* message);
  // Renders the mix and measures it: integrated and short-term loudness, true peak.
  bool analyzeMix(std::string* message);
  bool isImplemented(Command c) const;
  // Markers, groups and display state (kept with the app, not in the session file yet)
  int addMarker(std::int64_t frame, const std::string& name = {});
  std::size_t markerCount() const { return markers_.size(); }
  bool musicCommandFromText(const std::string& lowered, std::string& reply);
  int addGroup(const std::string& name, const std::vector<session::TrackId>& members);
  std::size_t groupCount() const { return groups_.size(); }
  void setGroupActive(int index, bool on) { if (index >= 0 && index < static_cast<int>(groups_.size())) groups_[static_cast<std::size_t>(index)].active = on; }
  void setMuteGrouped(session::TrackId t, bool on);
  void setSoloGrouped(session::TrackId t, bool on);
  void setArmGrouped(session::TrackId t, bool on);
  // Input monitoring: Auto -> Input -> Off -> Auto.
  void cycleMonitor(session::TrackId t);
  // Special Paste: `repeats` copies in a row, `gapSeconds` apart; merge keeps what is underneath instead of replacing it.
  // Capture Clip: the selected range on the selected track becomes a clip of its own.
  bool captureClip();

  // ---- Extensions: session-wide tools that are not tied to a track (the Extensions menu). The built-in ones are the Stem Separator and the Sound
  // Library; a program that embeds the app can register more. An extension draws its own window contents through ImGui and uses the App's public calls.
  struct Extension { std::string id, name, description; std::function<void(App&)> draw; };
  // ---- Wezt HeadFit: headphone monitoring through a personal head model (a monitoring stage on the device output; bounces never use it).
  void setHeadphoneMonitor(bool on);
  bool headphoneMonitor() const { return headphoneOn_; }
  void setHeadProfile(const immersive::HeadProfile& p);              // re-fits the monitor; also remembered in the profile file
  const immersive::HeadProfile& headProfile() const { return headMonitor_.profile(); }
  bool saveHeadProfile(const std::string& path = {}) const;          // default: next to the settings file
  bool loadHeadProfile(const std::string& path = {});
  bool headFitTestClicks(bool on);                                   // a click train hard left on a throwaway track, to match the delay by ear
  void registerExtension(Extension e);
  const std::vector<Extension>& extensions() const { return extensions_; }
  void openExtension(const std::string& id, bool open = true);
  bool extensionOpen(const std::string& id) const { return openExtensions_.count(id) != 0; }
  // Stem Separator: splits the selected clip into Vocals, Drums, Bass and Other (the built-in DSP splitter, or Demucs when it is installed).
  enum class StemState { Idle, Working, Ready, Failed };
  bool stemSeparate(bool preferNeural, int stems = 4, bool highQuality = false);  // stems 4 or 6      // starts it in the background; false when no clip is selected
  void stemWait();                           // blocks until a running split is done (tests)
  StemState stemState() const { return stemState_; }
  const std::string& stemMessage() const { return stemMessage_; }
  const music::StemSet& stems() const { return stemSet_; }
  bool stemPreview(int index);               // plays one stem alone from the start; -1 stops
  int stemPreviewing() const { return stemPreviewIdx_; }
  int stemAddTracks(unsigned mask);          // a new track per stem whose bit is set (bit 0 Vocals, 1 Drums, 2 Bass, 3 Other, 4 Guitar, 5 Keys); returns how many
  // Sound Library: audio files in folders you choose; audition and put on a track at the playhead.
  // ---- Partner libraries (see library/connectors.h): folders that Splice, Soundly, Pro Sound Effects or you keep sounds in, and online
  // search of Freesound (needs your API key) and Openverse. Online results keep their licence and author; every sound placed is added to a credits list.
  using Downloader = std::function<bool(const std::string& url, const std::string& destPath, std::string* error)>;
  bool connectorSetFolder(const std::string& name, const std::string& folder);   // remembered; its sounds join the Sound Library
  std::string connectorFolder(const std::string& name) const;
  void connectorSetFreesoundKey(const std::string& key);
  const std::string& freesoundKey() const { return connectors_.freesoundKey; }
  bool onlineSearch(const std::string& source, const std::string& query);        // "freesound" or "openverse"; in the background
  bool onlinePlace(std::size_t hitIndex);                                         // downloads that result and puts it on the selected track at the playhead
  void onlineWait();                                                              // blocks until the running request is done (tests)
  bool onlineBusy() const { return onlineFuture_.valid(); }
  const std::vector<library::SoundHit>& onlineHits() const { return onlineHits_; }
  const std::string& onlineMessage() const { return onlineMessage_; }
  void setOnlineBackend(library::Fetcher fetch, Downloader download) { fetcher_ = std::move(fetch); downloader_ = std::move(download); }   // tests; the default uses https through curl
  std::vector<std::string> libraryCredits() const;                                // one line per online sound placed in this project
  bool exportCredits(const std::string& path) const;
  void libraryAddFolder(const std::string& dir);
  const std::vector<std::string>& libraryFiles() const { return libraryFiles_; }
  bool libraryInsert(const std::string& path);   // on the selected track at the playhead
  void libraryScan();
  // ---- Pitch Editor: note-level pitch editing of the selected monophonic clip (music/note_edit.h). Analyze, change notes, Apply writes a new file.
  int pitchEditorAnalyze();
  std::vector<music::PitchNote>& pitchNotes() { return pitchNotes_; }
  void pitchEditorSnap(int root, bool minor, bool chromatic, double strength);
  void pitchEditorDrag(std::size_t note, double dSeconds, double dSemitones, bool snapSemitone = false);   // what dragging a note in the view does
  int pitchSelected() const { return pitchSel_; }
  bool pitchEditorSplit(std::size_t note, long long atFrame = -1);   // cut a note in two (default: in the middle); the halves are measured again
  bool pitchEditorMerge(std::size_t note);                            // join a note with the next one
  void pitchEditorSetLevel(std::size_t note, double db);   // what dragging a note's level bar does (limited to -24..+12 dB)
  // Undo/redo of note edits before Apply: every finished edit (drag released, button pressed) is one step.
  void pitchEditorCommit();
  bool pitchEditorUndo();
  bool pitchEditorRedo();
  void setPitchKey(int root, bool minor) { pitchKeyRoot_ = root; pitchKeyMinor_ = minor; }   // the key drawn as guide rows and used by Snap to key
  // Selection: click a note in the view or the list; Shift or Ctrl adds or removes. Drag, level, snap and reset act on the whole selection (snap: when two or more are selected).
  void pitchSelect(int note, bool additive = false);
  const std::set<int>& pitchSelection() const { return pitchMulti_; }
  std::vector<std::size_t> pitchTargets(std::size_t note) const;
  // Selects every note whose bar touches the box (frames, MIDI pitch); additive keeps the current selection. What the rubber band does on release.
  void pitchSelectBox(double frame0, double frame1, double midi0, double midi1, bool additive = false);
  int pitchSelectTimeRange(double fromS, double toS, bool additive = false);   // selects every note touching the range (seconds from the clip start); returns how many
  int pitchSelectPitchRange(double loMidi, double hiMidi, bool additive = false);   // selects by detected pitch (inclusive, rounded to a semitone)
  int pitchSelectPitchText(const std::string& lowest, const std::string& highest, bool additive = false);   // the pitch fields: names or MIDI numbers, empty = open; -1 for bad text
  // Selects the notes that match every filter at once: time range (seconds, to < from is swapped), pitch range (names or MIDI numbers, empty = open) and
  // edit state (0 any, 1 edited only, 2 untouched only). Returns how many, or -1 for a note text it cannot read (selection kept).
  int pitchSelectWhere(double fromS, double toS, const std::string& lowest, const std::string& highest, int editState, bool additive = false);
  // Named selections: remembers the selected notes under a name, on the clip (saved with the project; see Clip::noteSets). A selection is kept as the time
  // spans of its notes, so Recall still finds them after a new analysis, a split or a join (a note is picked when its middle lies in a saved span).
  bool pitchSaveSelection(const std::string& name);
  int pitchRecallSelection(const std::string& name, bool additive = false);   // how many notes, or -1 when there is no such selection
  bool pitchDeleteSelection(const std::string& name);
  std::vector<std::string> pitchSavedSelections() const;   // in the user's order
  int pitchImportSelectionsFromCsv(const std::string& path);   // recreates the groups named in an edit list's selection column on the clip (names that exist are kept); how many added, -1 on a bad file
  bool pitchCopySelectionToSelectedClip(const std::string& name);   // to the clip selected in the edit view, matched by place on the timeline
  // The saved Pitch Editor selections of the clip selected in the edit view (name and how many notes it was saved with), in order; the clip menu lists them.
  std::vector<std::pair<std::string, int>> selectedClipPitchSelections() const;
  bool renameSelectedClipSelection(const std::string& from, const std::string& to);   // from the clip menu: no Pitch Editor needed
  bool deleteSelectedClipSelection(const std::string& name);
  // Where a clip's saved selections sit on the timeline: one band per saved span (row = the selection's place in the user's order), in timeline frames
  // and clipped to the part of the clip that plays. Drawn as thin bars at the bottom of the clip in the edit view.
  struct SelectionBand { int row; std::int64_t start, end; int color; int group; };   // row on the clip, span in timeline frames, colour number, place in the clip's list
  static std::vector<SelectionBand> clipSelectionBands(const session::Clip& c);
  // Choosing a group's colour and showing or hiding its bar (both are saved with the clip): from the clip menu (selected clip) or from the Pitch Editor (analyzed clip).
  bool setSelectedClipSelectionColor(const std::string& name, int colorNumber);
  bool setSelectedClipSelectionHidden(const std::string& name, bool hidden);
  bool selectedClipSelectionHidden(const std::string& name) const;
  bool pitchSetSelectionColor(const std::string& name, int colorNumber);
  bool pitchSetSelectionHidden(const std::string& name, bool hidden);
  bool pitchSelectionHidden(const std::string& name) const;
  bool pitchStepWrap() const { return pitchStepWrap_; }                    // Next/Previous Pitch Selection go round from the last group to the first (and back)
  void setPitchStepWrap(bool on) { pitchStepWrap_ = on; saveStepSettings(); }
  int pitchStepPadMs() const { return pitchStepPadMs_; }                  // lead-in and tail (ms) around the looped group
  void setPitchStepPadMs(int ms) { pitchStepPadMs_ = std::clamp(ms, 0, 2000); saveStepSettings(); }
  void saveStepSettings();                                                 // writes the three step settings into the project (saved with it)
  void loadStepSettings();                                                 // reads them back (after a project is opened)
  bool pitchStepLoop() const { return pitchStepLoop_; }                    // stepping also sets the loop-playback region to the group's first note
  void setPitchStepLoop(bool on) { pitchStepLoop_ = on; saveStepSettings(); }
  bool stepPitchSelection(int direction);                                  // +1 / -1: the next / previous saved group of the selected track after the playhead (by its first note): selects its clip, zooms and moves the playhead there
  bool pitchFocusSelection(session::TrackId t, int clipId, const std::string& name);   // zooms the edit view to the group's first note and puts the playhead there
  std::string pitchSelectionsSummary() const;                               // every saved selection of every track, in words (the assistant's answer)
  int trackPitchSelectionCount(session::TrackId t) const;                   // saved Pitch Editor selections over all clips of the track
  bool pitchOpenSelectionOn(session::TrackId t, int clipId, const std::string& name);   // selects that clip and opens the group in the Pitch Editor
  void drawPitchSelectionList(session::TrackId t);                          // the body of the per-track selection list popup (clips and their groups; click one to open it)
  bool trackHasPitchSelections(session::TrackId t) const;                  // any clip of the track has a saved Pitch Editor selection (the header's "bars" chip shows then)
  bool showSelectionBands() const { return showSelectionBands_; }          // all bars on or off in the edit view (a view setting: not saved)
  void setShowSelectionBands(bool on) { showSelectionBands_ = on; }
  static int drawColorChoice(int current);                                 // a row of the twelve colours; returns the one clicked this frame, else -1
  static constexpr int kBandRows = 6;                                    // rows drawn on a clip: group n (from 0) sits on row n % 6, a later group over an earlier one where they overlap
  static constexpr int kBandColors = 12;                                 // palette size; a group's colour number wraps around it
  static unsigned selectionBandColor(int colorNumber);                   // ImU32 colour of a colour number; the menu, the editor buttons and the bars all use it
  static std::string selectionBandTip(const session::Clip& c, std::int64_t frame, int row);   // "name  (n notes)" for the group under a pointer, or empty
  int selectionColorOfSelectedClip(const std::string& name) const;         // colour number of a group of the clip selected in the edit view (-1 if none)
  int pitchSelectionColor(const std::string& name) const;                  // the same for the clip open in the Pitch Editor
  static std::string selectionAtBand(const session::Clip& c, std::int64_t frame, int row);   // name of the group whose band on `row` covers the timeline frame, or empty
  static int selectionBandRowAt(float laneTopY, float laneH, float y, float rowH);          // which band row a y position in a lane is on, or -1
  bool pitchOpenSelection(const std::string& name);   // opens the Pitch Editor on the selected clip, analyzes it and selects that saved group
  bool pitchRenameSelection(const std::string& from, const std::string& to);
  bool pitchMoveSelection(const std::string& name, int step);   // -1 one place earlier, +1 one place later
  std::vector<std::string> pitchSelectionLabels() const;       // per note: the saved selections it belongs to (the CSV's selection column)
  std::set<int> pitchSavedNotes(const std::string& name) const;   // the notes of a saved selection in the current analysis (what hovering its button outlines)
  const std::set<int>& pitchHighlight() const { return pitchHover_; }
  void pitchSelectAll();
  void pitchInvertSelection();
  bool pitchCopyEdits(std::size_t note);   // remembers pitch, straighten, level and length edits of one note
  int pitchPasteEdits();                   // puts them on every selected note; returns how many
  void pitchEditorResetNote(std::size_t note);   // clears every edit on one note
  bool pitchHandleKey(int imguiKey, bool ctrl, bool shift);   // Ctrl+Z / Ctrl+Shift+Z / Ctrl+Y / Delete while the Pitch Editor has focus; true when used
  bool pitchKeysActive() const;
  void pitchEditorReset();
  bool editPitchOfSelection();      // the clip menu's "Edit pitch of notes...": opens the Pitch Editor and analyzes the selected clip
  bool previewPitchEdit(bool on);   // plays the edited clip on a throwaway track (sentinel 96) until stopped
  bool pitchEditorApply();
  const std::vector<std::string>& pitchCsvWarnings() const { return pitchCsvWarnings_; }   // mismatches found by the last import
  bool pitchEditorImportCsv(const std::string& path);   // loads an exported edit list onto the analyzed notes (one undo step in the editor)
  bool pitchEditorExportCsv(const std::string& path, bool onlyEdited = false);   // the edit list, one row per note (see music::pitchEditsToCsv)
  // ---- Interchange: OpenTimelineIO (all tracks, sample accurate) and CMX3600 EDL (one track, frame accurate). Imports add new tracks; media is found
  // by path, then by file name in the project audio folder, sound folders and partner folders; what is not found becomes an offline clip.
  bool exportOtio(const std::string& path);
  bool exportEdl(const std::string& path, session::TrackId track, int fps);
  bool importOtio(const std::string& path);
  bool importEdl(const std::string& path, int fps);
  const std::vector<std::string>& interchangeWarnings() const { return interchangeWarnings_; }
  const std::string& interchangeReport() const { return interchangeReport_; }
  // ---- Workspace: every audio file in your sound folders, the partner folders and this project's audio folder, with its length, sample rate and
  // channels, searchable ("kick len>1 stereo", "rate=48000"), sortable, previewable, and placeable on the selected track or on a new one.
  void workspaceScan();                                              // (re)reads the folders; the Workspace window does this when it is opened
  const std::vector<library::WsEntry>& workspaceAll() const { return workspace_; }
  std::vector<library::WsEntry> workspaceList(const std::string& query, library::WsSort by, bool ascending) const;
  bool workspacePreview(const std::string& path, bool on);           // plays the file from the start on a throwaway soloed track; false stops
  int workspacePreviewing() const { return stemPreviewIdx_ == 97 ? 1 : 0; }
  bool workspaceInsert(const std::string& path, bool onNewTrack);    // at the playhead on the selected track, or on a new track named after the file
  int workspaceUsage(const std::string& path) const;                 // how many clips of this project play that file
  // Project Browser: the sessions (.wezt files) found in a folder and the folders below it (three levels), newest first.
  struct ProjectEntry { std::string path, name; std::uintmax_t bytes = 0; std::int64_t modified = 0; };
  static std::vector<ProjectEntry> scanProjects(const std::string& dir);
  void scanBrowser();
  void setBrowserFolder(const std::string& dir) { browserDir_ = dir; scanBrowser(); }
  const std::vector<ProjectEntry>& browserRows() const { return browserRows_; }
  // Freeze: renders the track to a new track and mutes the original; Unfreeze undoes it. Toggled with Ctrl+Alt+Shift+F.
  bool freezeTrack(session::TrackId t);
  bool unfreezeTrack(session::TrackId t);
  bool isFrozen(session::TrackId t) const { return frozen_.count(t) != 0; }
  // ---- Trimmer variants
  TrimMode trimMode() const { return trimMode_; }
  void setTrimMode(TrimMode m) { trimMode_ = m; }
  dsp::ElasticMode trimElasticMode() const { return trimElastic_; }
  void setTrimElasticMode(dsp::ElasticMode m) { trimElastic_ = m; }
  // Moves one edge of a clip to `newPos` (timeline frames) in the current trim mode. Standard trims; Time stretches the clip's audio so it fills
  // exactly the new length (a quarter to four times the old one); Loop repeats the content when the edge goes outward and trims when it goes inward.
  // Returns false (with a status message) when nothing could be done. Undoable (a stretched clip keeps its new file; undo points back at the old one).
  // While a Time trim is being dragged: the stretch the timeline is showing (1 = unchanged); 0 when no Time or Loop trim is in progress.
  double liveTrimRatio() const { return trimLiveRatio_; }
  bool trimClipEdge(session::TrackId track, int clipId, bool startEdge, std::int64_t newPos);
  // ---- Routing Folders (Extensions > Routing Folders, or the FOLDERS button): a folder is a bus; its members are routed to it, it has its own
  // fader and mute, and a closed folder folds its tracks out of the timeline.
  session::BusId createFolder(const std::string& name, const std::vector<session::TrackId>& members);   // -1 when nothing was added
  bool dissolveFolder(session::BusId folder);
  // ---- Mixer meters: peak (default), VU, or K-System K-20 / K-14 / K-12 (see dsp/meters.h). Remembered between runs.
  enum class MeterMode { Peak = 0, Vu = 1, K20 = 2, K14 = 3, K12 = 4 };
  MeterMode meterMode() const { return static_cast<MeterMode>(prefs_.meterMode); }
  void setMeterMode(MeterMode m);
  int vuReferenceDb() const { return prefs_.vuReferenceDb; }
  void setVuReferenceDb(int dbfs);                    // where 0 VU sits, -24..-12 dBFS
  // The reading the mixer shows for a strip channel in the current mode (dB on that mode's scale; the peak mode gives dBFS).
  float meterReading(const session::Strip* strip, std::size_t channel);
  // Offline effects (AudioSuite-style): a built-in effect with your own settings (normalized 0..1 per parameter id) applied to the selected clip or to
  // every clip on the selected track, each into a new file; and a 5-second preview of the selected clip through it.
  std::vector<plugins::ParamInfo> offlineEffectParameters(const std::string& effect) const;
  int applyOfflineEffect(const std::string& effect, const std::vector<std::pair<unsigned, double>>& params, bool wholeTrack);
  bool previewOfflineEffect(const std::string& effect, const std::vector<std::pair<unsigned, double>>& params, bool on);
  // Clip colour: 0 = the track's colour, 1..8 = palette. The Clip FX window has swatches; Ctrl+Alt+K cycles.
  int selectedClipColor() const;
  bool setClipColor(session::TrackId t, int clipId, int color);
  // MIDI output: the keyboard's notes and the MIDI parts go to a hardware device (the output chooser in the Piano Roll). The test hook takes any device.
  bool openMidiOut(std::size_t index);
  // Real-Time Properties of a part: transpose, velocity, length and quantize applied when it plays.
  bool setPartRealTime(int part, const music::RealTime& rt) { if (part < 0 || part >= static_cast<int>(midiParts_.size())) return false; midiParts_[static_cast<std::size_t>(part)].rt = rt; return true; }
  void closeMidiOut();
  void setMidiOutput(std::unique_ptr<midi::IMidiOutput> dev);
  bool hasMidiOutput() const { return hwOut_ != nullptr; }
  bool pasteSpecial(int repeats, double gapSeconds, bool merge);
  // Time operations across the whole session (all tracks' clips, automation and markers): open a gap of `len` frames at `at`, or remove [a, b) and close it.
  const std::vector<Marker>& markerList() const { return markers_; }
  bool insertTime(std::int64_t at, std::int64_t len);
  bool cutTime(std::int64_t a, std::int64_t b);
  // Spot: moves a clip so it starts exactly at `newStart` (frames).
  bool spotClip(session::TrackId t, int clipId, std::int64_t newStart);
  // Loads the selected timeline clip (the part it plays) as the sampler's sample, replacing the current one.
  bool loadSelectedClipIntoSampler(instruments::Sampler* s);
  // Records the audio input into the sampler on `samplerTrack`; stop it (the button, or by stopping the transport) and the take becomes the sample.
  bool startSamplerRecording(session::TrackId samplerTrack);
  void stopSamplerRecording();
  bool samplerRecording() const { return sampRecActive_; }
  // Time-stretches the sampler's sample from `sourceBpm` to the project tempo (offline, pitch unchanged). The patch still refers to the original file.
  bool sampleFollowTempo(instruments::Sampler* s, double sourceBpm);
  // Captures a keyboard note into the selected MIDI part while the transport records. False when not recording or no part is selected.
  bool recordMidiNote(bool down, int pitch, int velocity);
  void setTrackHidden(session::TrackId t, bool hidden) { if (hidden) hidden_.insert(t); else hidden_.erase(t); }
  bool trackPinned(session::TrackId t) const { return pinned_.count(t) != 0; }
  void togglePinned(session::TrackId t) { if (!pinned_.erase(t)) pinned_.insert(t); }
  bool trackHidden(session::TrackId t) const { return hidden_.count(t) != 0 || session_->trackFolded(t); }   // hidden by the user, or folded away in a closed Routing Folder
  void nudgeSelectedClip(int direction);              // by the nudge value in the toolbar
  void storeZoomPreset(int slot);                     // 0..4
  bool recallZoomPreset(int slot);
  const std::string& sessionName() const { return sessionName_; }

  // ---- undo / redo (every clip edit, including mouse drags, becomes one step) ----
  bool undoEdit();
  bool redoEdit();
  const edit::UndoStack& undoStack() const { return undo_; }
  void stripSilenceSelected();
  // ---- memory locations window and the local assistant ----
  void showMemory(bool on) { showMemory_ = on; }
  void showClips(bool on) { showClips_ = on; }
  void showVoiceBank(bool on) { showVoiceBank_ = on; }
  void showPluginParams(bool on) { showPlugParams_ = on; }
  void setEditorHost(EditorHost* h) { editorHost_ = h; }
  void openPluginEditor(int track, int insert) { openEditorWindow(track, insert); }
  std::size_t openEditorCount() const { return editors_.size(); }
  void selectPluginParam(int track, int insert, int param) { ppTrack_ = track; ppInsert_ = insert; ppParam_ = param; }
  void showPianoRoll(bool on) { showPianoRoll_ = on; }
  void showScore(bool on) { showScore_ = on; }

  // ---- MIDI parts: note lists edited in the piano roll and the score, saved next to the session ----
  // `liveTrack` names the track whose instruments play this part live from the sequencer (empty = the
  // part only plays when rendered). `liveOwned` marks a track Wezt made for it (it follows the part's instrument).
  struct MidiPart { std::string name, instrument = "keys"; music::MidiClip clip; music::RealTime rt; bool mpe = false; std::string liveTrack; bool liveOwned = false; std::uint64_t liveHash = 0; };
  const std::vector<MidiPart>& midiParts() const { return midiParts_; }
  int selectedMidiPart() const { return selPart_; }
  void selectMidiPart(int i) {
    if (i < -1 || i >= static_cast<int>(midiParts_.size())) return;
    selPart_ = i;
    roll_.load(i >= 0 ? midiParts_[static_cast<std::size_t>(i)].clip : music::MidiClip{});
    int hi = 0, lo = 127;                       // show the part's range in the piano roll
    for (std::size_t k = 0; k < roll_.size(); ++k) { hi = std::max(hi, roll_.note(k).pitch); lo = std::min(lo, roll_.note(k).pitch); }
    rollTopPitch_ = roll_.size() ? std::min(127, (hi + lo) / 2 + 14) : 84;
    rollScrollBeat_ = 0.f;
  }
  int newMidiPart(const std::string& name, const std::string& instrument = "keys");
  int importMidiFile(const std::string& path, std::string* error = nullptr);    // adds one part per track with notes
  bool exportMidiPart(int index, const std::string& path);
  bool removeMidiPart(int index);
  // Applies `f` to the selected part's notes as one undo step.
  bool editMidiPart(int index, const std::string& label, const std::function<void(edit::PianoRoll&)>& f);
  // Plays the part with the built-in instrument and puts the result on a new audio track.
  bool renderMidiPart(int index);
  // Live MIDI: the part plays through the instruments on `trackName` (a track with a Wezt Synth, the
  // sampler, or any instrument plug-in) in step with the transport. Empty name = stop playing live.
  bool setMidiPartTarget(int index, const std::string& trackName);
  // Makes a track with a Wezt Synth for the part (named "<part> (live)") and plays the part on it.
  bool playMidiPartLive(int index);
  // Names of the tracks that have an instrument and so can play a part.
  std::vector<std::string> midiTargetTracks() const;
  // Click-a-key preview: starts/stops a note on the selected part's track (making a synth track if the part has none).
  bool previewNote(int pitch, bool down, int velocity = 100);
  int previewingKey() const { return previewKey_; }   // the key sounding from a click or preview, or -1
  void syncLiveMidi();
  void watchAudioDevice();   // the sound device was unplugged or taken over: say so, and reconnect when it is back
  bool openHardwareMidi(std::size_t index);   // a connected MIDI keyboard plays the selected part's instrument
  void closeHardwareMidi();
  std::string hardwareMidiName() const { return hwMidi_ ? hwMidi_->name() : std::string(); }
  void pollHardwareMidi();
  // Sings the lyrics over the part's notes (formant synthesizer, no trained model) onto a new audio track.
  bool singMidiPart(int index, const std::string& lyrics, const std::string& voice, int choirVoices, std::string* message = nullptr, double humanize = 0.7, double room = 0.15, const std::string& character = {}, const std::string& bank = {});
  edit::PianoRoll& pianoRoll() { return roll_; }
  bool saveMidiParts(const std::string& sessionPath) const;     // writes <session>.midi (removes it when there are no parts)
  bool loadMidiParts(const std::string& sessionPath);
  // One row per clip of every track's live playlist, in timeline order. Used by the Clips window.
  struct ClipRow { session::TrackId track; int clip; std::string trackName, name; std::int64_t start, length; float gainDb; bool muted, locked; };
  std::vector<ClipRow> clipRows() const;
  // Clips window actions (also what the buttons call)
  bool renameClip(session::TrackId t, int clip, const std::string& name);
  // Batch rename. Scope: the selected track's clips, every track's clips, or the clips that start inside the current range. `files` also renames the
  // audio files behind them, but only files inside this project's audio folder (never your own library); a name already taken gets _2, _3 ...
  // Renaming files cannot be undone, so the undo history is cleared when it happens.
  enum class RenameScope { SelectedTrack, AllTracks, Range };
  struct RenameLine { session::TrackId track; int clip; std::string from, to; };
  std::vector<RenameLine> batchRenamePreview(const edit::RenameSpec& spec, RenameScope scope) const;
  struct RenameResult { int clips = 0, files = 0, skipped = 0; std::string message; };
  RenameResult batchRename(const edit::RenameSpec& spec, RenameScope scope, bool files);
  bool deleteClip(session::TrackId t, int clip);
  bool muteClip(session::TrackId t, int clip, bool on);
  bool setClipGainDb(session::TrackId t, int clip, float db);
  bool locateClip(session::TrackId t, int clip);
  void showAssistant(bool on) { showAssistant_ = on; }
  void setAssistantDir(const std::string& dir);          // default: ~/.wezt
  ai::Assistant& assistant();
  std::string assistantSay(const std::string& text);     // what typing in the panel does

 private:
  // frame pieces
  void handleKeys();
  void drawMenu();
  void drawTransport();
  void drawEdit();
  void drawMix();
  void drawSamplerWindow();
  void drawImmersiveWindow();
  void drawFileDialog();
  void drawStatus();
  void drawTitle();
  void drawOverview();
  void drawSidebar(float height);
  void drawBottomTabs();
  void drawAssistantWindow();
  void drawMemoryWindow();
  void drawClipsWindow();
  void drawPianoRollWindow();
  void drawVoiceBankWindow();
  void drawPluginParamsWindow();
  void drawPluginBrowser();
  void openEditorWindow(int track, int insert);
  void serviceEditors();   // each frame: resize, and close what the user closed or what no longer exists
  std::string voiceDir() const;
  void drawScoreWindow();
  void watchEdits();
  // MIDI recording: while the transport records, notes from the keyboard are captured into the selected MIDI part (beats from the timeline
  // start, so the part plays them back in step) and committed as one undo step when recording stops.
  void commitRecordedMidi();
  void commitRecordedTakes();   // recorded audio becomes clips once the transport has stopped
  bool wasRecording_ = false, takesPending_ = false;
  int midiRecPart_ = -1; std::map<int, std::pair<double, int>> midiHeld_; std::vector<music::Note> midiTaken_; bool midiWasRecording_ = false;
  bool sessionCommandFromText(const std::string& text, std::string& reply);
  template <class F> void forGroup(session::TrackId t, F f);
  std::int64_t nudgeFrames() const;

  // helpers
  std::int64_t position() const;
  std::int64_t gridFrames() const;
  std::int64_t snap(std::int64_t f) const;
  std::int64_t endOfSession() const;
  const PeakCache& peaksFor(const std::shared_ptr<const AudioBuffer>& a);
  void addTrackQuick(bool mono);
  void splitSelectedClip();
  void duplicateSelectedClip();
  void copySelectedClip(bool cut);
  void pasteClip();
  void openSpot();
  void drawTimeOpsWindow();
  void drawExtensions();
  void drawHeadFit();
  void drawRoutingFolders();
  bool trimClipEdgeNoUndo(session::TrackId track, int clipId, bool startEdge, std::int64_t newPos);
  void drawPartners();
  void onlinePoll();
  void connectorLoad();
  void attachHeadphoneStage();
  void drawStemSeparator();
  void drawSoundLibrary();
  void drawWorkspace();
  void drawInterchange();
  void drawPitchEditor();
  bool interchangePlace(const io::EditTimeline& tl);
  void placeTimeline(const io::EditTimeline& tl, std::vector<session::TrackId>& made, int& clips, int& offline);
  void registerBuiltInExtensions();
  void stemStopPreview();
  void stemPoll();
  library::Settings connectors_; library::Fetcher fetcher_; Downloader downloader_;
  struct OnlineResult { int kind = 0; bool ok = false; std::string message; std::vector<library::SoundHit> hits; library::SoundHit hit; AudioBuffer audio; };   // kind 1 search, 2 place
  std::future<OnlineResult> onlineFuture_; std::vector<library::SoundHit> onlineHits_; std::string onlineMessage_; session::TrackId onlineTrack_ = -1; std::int64_t onlineAt_ = 0;
  char partnerQuery_[128] = ""; char partnerKey_[96] = ""; char partnerFolder_[512] = "";
  std::set<session::TrackId> folderPick_; char folderName_[48] = "Folder";
  immersive::HeadphoneMonitor headMonitor_; bool headphoneOn_ = false; double headFitMatchMs_ = 0.5; char headFitCirc_[16] = "570"; char headFitName_[64] = "";
  std::vector<Extension> extensions_; std::set<std::string> openExtensions_;
  StemState stemState_ = StemState::Idle; std::string stemMessage_; music::StemSet stemSet_; std::int64_t stemStart_ = 0; std::string stemName_;
  struct StemResult { bool ok = false; std::string message; music::StemSet set; };
  std::future<StemResult> stemFuture_; int stemPreviewIdx_ = -1; session::TrackId stemPreviewTrack_ = -1; std::vector<session::TrackId> stemSoloAside_;
  std::int64_t pitchOffsetFrames_ = 0; std::set<int> pitchHover_; std::string pitchCsvPath_; std::vector<std::string> pitchCsvWarnings_; std::vector<music::PitchNote> pitchNotes_; std::vector<float> pitchWave_; AudioBuffer pitchAudio_; std::size_t pitchLen_ = 0; std::set<int> pitchMulti_; std::array<double, 4> pitchClip_{}; double pitchBand_[2] = {0, 0}; bool pitchClipValid_ = false, pitchBandOn_ = false, pitchBandAdd_ = false; int pitchScrollTo_ = -1, pitchFocusFrame_ = -100, pitchSel_ = -1, pitchLevelSel_ = -1, pitchKeyRoot_ = 0, pitchHistPos_ = -1; bool pitchKeyMinor_ = false; std::vector<std::vector<music::PitchNote>> pitchHist_; double pitchDragSemis_ = 0; session::TrackId pitchClipTrack_ = -1; int pitchClipId_ = -1;
  std::vector<std::string> interchangeWarnings_; std::string interchangeReport_, interchangePath_; int interchangeFps_ = 25;
  std::vector<library::WsEntry> workspace_; std::string wsQuery_; int wsSort_ = 0; bool wsAsc_ = true; std::string wsSelected_;
  std::vector<std::string> libraryDirs_, libraryFiles_; std::string libraryFilter_; std::string libraryPreviewTrackName_;
  void drawBrowserWindow();
  bool showBrowser_ = false; std::string browserDir_; std::vector<ProjectEntry> browserRows_;
  bool showBatchRename_ = false; edit::RenameSpec renameSpec_; int renameScope_ = 0; bool renameFiles_ = false; char renameBuf_[5][96] = {};
  void drawBatchRenameWindow();
  bool showTimeOps_ = false; double timeOpsLen_ = 1.0;
  void drawSpecialPasteWindow();
  void drawSpotWindow();
  bool showSpecialPaste_ = false, showSpot_ = false;
  int spotClip_ = -1, specialRepeats_ = 2; session::TrackId spotTrack_ = 0; double spotSeconds_ = 0.0, specialGap_ = 0.0; bool specialMerge_ = false;
  // The clips last copied or cut, with starts relative to the copied range (or 0 for a single clip). They share the audio data,
  // so nothing is duplicated in memory. clipboardLen_ is the length of the copied span.
  std::vector<session::Clip> clipboard_;
  std::int64_t clipboardLen_ = 0;
  void deleteSelectedClip();
  void fadeSelectedClip();
  void muteSelectedClip();
  void drawBigCounter();
  void drawClipFxWindow();
  void drawOfflineEffectPanel(bool haveClip);
  bool showClipFx_ = false;
  int offlineFxIndex_ = 0; std::vector<float> offlineFxParams_;
  float clipFxGainDb_ = 0.f, clipFxStretchPct_ = 100.f, clipFxSrcBpm_ = 120.f, clipFxSemis_ = 0.f; int clipFxMode_ = 0;
  float sampSrcBpm_ = 120.f;
  void groupTracksCommand();
  TimelineGeometry geo_;
  bool online_ = false;   // follow MIDI transport messages from the connected MIDI port
  bool showBigCounter_ = false, snapToGrid_ = false;
  std::int64_t prevSelStart_ = 0, prevSelEnd_ = 0, lastSelStart_ = 0, lastSelEnd_ = 0;
  void trackSelectionHistory();
  void trimSelectedClip(int how);   // 0 = to the selected range, 1 = start to the playhead, 2 = end to the playhead
  void insertSilenceAtSelection();
  void repeatSelection();
  void healSelectedClip();
  bool zoomedToSession_ = false;
  float prevFramesPerPixel_ = 0; double prevScroll_ = 0;
  void zoomTo(std::int64_t a, std::int64_t b);
  float meterLevel(const void* key, float peak);
  void openFileAction(const char* what);

  std::unique_ptr<session::Session> session_;
  std::unique_ptr<Engine> engine_;
  std::unique_ptr<audio::AudioDevice> device_;
  std::unique_ptr<audio::NullDevice> nullDevice_;
  Keymap keymap_;
  std::string status_ = "Ready";
  std::size_t quarantineShown_ = 0;   // how many muted plug-ins the user has already been told about
  void watchPluginFaults();
  bool quit_ = false, deviceRunning_ = false, deviceLost_ = false;
  std::string defaultOutId_, defaultInId_;   // the system defaults the open stream was made for
  double defaultCheckAt_ = 0;
  double deviceRetryAt_ = 0.0;

  Tool tool_ = Tool::Selector;
  TrimMode trimMode_ = TrimMode::Standard; dsp::ElasticMode trimElastic_ = dsp::ElasticMode::Polyphonic; std::int64_t trimPreview_ = -1; bool trimVariantDrag_ = false; double trimLiveRatio_ = 0.0;
  EditMode mode_ = EditMode::Slip;
  MainView view_ = MainView::Edit;
  session::TrackId selTrack_ = 0;
  int selClip_ = -1;
  std::int64_t selStart_ = 0, selEnd_ = 0;
  float framesPerPixel_ = 200.f;
  double scrollFrames_ = 0.0;
  float tempo_ = 120.f;
  int beatsPerBar_ = 4;
  const void* tempoSession_ = nullptr;   // the session whose tempo/beats the two fields above were last synced with
  bool followPlayhead_ = true, showTransportBar_ = true, metronome_ = false;
  bool dragging_ = false;
  float dragLaneTop_ = 0, dragLaneH_ = 1;   // the lane under a pencil drag
  std::int64_t pencilLast_ = -1;
  int dragKind_ = 0;               // 0 none, 1 move clip, 2 trim start, 3 trim end, 4 select range
  std::int64_t dragOrigin_ = 0, dragClipStart_ = 0, dragClipOffset_ = 0, dragClipLength_ = 0;
  bool timecode_ = true;
  std::vector<Marker> markers_;
  std::vector<TrackGroup> groups_;
  bool allGroupActive_ = false;
  std::set<session::TrackId> hidden_, pinned_;
  std::map<session::TrackId, std::pair<session::TrackId, bool>> frozen_;   // original -> (rendered track, original was muted)
  int firstTrack_ = 0, trackLevel_ = 1, gridIdx_ = 2, nudgeIdx_ = 3;
  float waveScale_ = 1.f, viewWidthPx_ = 1000.f;
  int pitchStepPadMs_ = 0;
  bool pitchStepWrap_ = false, pitchStepLoop_ = false;   // view settings for stepping through saved selections (not saved)
  bool showSelectionBands_ = true; bool showWaves_ = true, showMixFloat_ = false, showVolAuto_ = false; int autoLane_ = 0;   // autoLane_: 0 = volume, 1 = pan   // showVolAuto_: draw/edit volume automation on the timeline
  int volDrag_ = -1; int volDragTrack_ = -1;
  struct ZoomPreset { bool set = false; float fpp = 200.f; double scroll = 0.0; } zoomPresets_[5];
  std::string sessionName_ = "Untitled Session";

  std::unordered_map<const AudioBuffer*, PeakCache> peaks_;
  std::unordered_map<const void*, float> meters_;
  std::unordered_map<const session::Strip*, std::array<float, 2>> levels_;  // smoothed peak per strip, refreshed once per frame
  void updateMeters();

  // windows
  bool showSampler_ = false, showImmersive_ = false, showKeymap_ = false, showNewTrack_ = false;
  std::string newTrackName_ = "Audio";
  bool newTrackMono_ = true;
  std::string dialogKind_, dialogPath_;
  std::string dialogMessage_;
  bool dialogOpen_ = false;

  // undo, memory, assistant
  edit::UndoStack undo_;
  std::unique_ptr<agent::PluginAgent> pluginAgent_;
  const session::Session* pluginAgentFor_ = nullptr;
  bool pluginCommandFromText(const std::string& low, std::string& reply);
  std::map<session::TrackId, std::vector<session::Clip>> snap_;
  bool snapInit_ = false;
  Prefs prefs_;
  bool showSettings_ = false, introReplay_ = false, browsing_ = false;
  std::string browseDir_, introSoundMsg_, introPathEdit_;
  std::unique_ptr<IntroPlayer> introPreview_;
  void drawSettings();
  bool showMemory_ = false, showAssistant_ = false, showClips_ = false, showPianoRoll_ = false, showVoiceBank_ = false, showPlugParams_ = false, showScore_ = false;
  std::vector<MidiPart> midiParts_;
  int selPart_ = -1;
  edit::PianoRoll roll_;
  // piano roll view and drag state
  float rollPxPerBeat_ = 64.f, rollRowH_ = 14.f, rollScrollBeat_ = 0.f; int rollTopPitch_ = 96, rollGridIdx_ = 2; bool rollDraw_ = true;
  int rollDrag_ = 0; double rollDragBeat_ = 0; int rollDragPitch_ = 0; edit::PianoRoll rollStart_; float rollBandX_ = 0, rollBandY_ = 0;
  struct OpenEditor { int window; plugins::IPluginInstance* instance; std::string title; };
  std::vector<OpenEditor> editors_;
  EditorHost* editorHost_ = nullptr;
  bool showPluginBrowser_ = false, pbScanned_ = false, pbSafe_ = false;   // the plug-in browser window
  std::vector<plugins::LibraryEntry> pbEntries_;
  std::string pbFilter_, pbMessage_;
  int ppTrack_ = -1, ppInsert_ = 0, ppParam_ = -1, ppDrag_ = -1; bool ppWrite_ = false, ppWasPlaying_ = false;   // Plugin Parameters window
  int rollChar_ = 0; std::string rollBank_;   // voice character (0 = none) and voice bank name (empty = synthesizer)
  std::string bankName_ = "my voice", bankStatus_; int bankTrack_[9] = {-1, -1, -1, -1, -1, -1, -1, -1, -1}; int bankCons_[22] = {-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1}; bool bankConsent_ = false;
  std::string rollLyrics_; int rollVoice_ = 2; int rollChoir_ = 1; float rollHuman_ = 0.7f, rollRoom_ = 0.15f;
  std::unique_ptr<midi::IMidiOutput> hwOut_; std::int64_t outLastPos_ = 0; bool outWasPlaying_ = false, outSounding_ = false;
  struct OutSeq { std::shared_ptr<const session::MidiSequence> seq; std::uint64_t hash = 0; };
  std::vector<OutSeq> outSeq_;
  void pumpMidiOut();
  void finishSamplerRecording();
  int sampRecWait_ = 0;
  bool sampRecActive_ = false; session::TrackId sampRecTrack_ = 0, sampRecOwner_ = 0; std::vector<session::TrackId> sampRecAside_;
  void midiOutAllOff();
  std::unique_ptr<midi::IMidiInput> hwMidi_; std::string hwTrack_; bool hwTried_ = false; double hwActivityAt_ = -1.0;
  int previewKey_ = -1; double previewOffAt_ = -1; std::string previewTrack_; float lastLiveTempo_ = 0.f;
  bool addAudioTrack(const std::string& name, const AudioBuffer& audio);
  int scoreClef_ = -1; int scoreBeatsPerBar_ = 4; int scoreKeyRoot_ = 0, scoreKeyMode_ = 0;
  std::unique_ptr<ai::Assistant> assistant_;
  std::string assistantDir_;
  std::vector<std::pair<bool, std::string>> chat_;   // {fromUser, text}
  std::string chatInput_, playlistInput_;
  bool chatScroll_ = false;
  int llmPort_ = 8080;
  bool llmOn_ = false;

  // sampler editor
  int selZone_ = 0;
  std::string samplerPath_;
  int sliceCount_ = 8;
  float keyboardVelocity_ = 100.f;
  int heldKey_ = -1;
  int lfoTarget_[2] = {0, 1};
  int lfoTab_ = 0, sliceMode_ = 0, startKey_ = 48, snapMode_ = 1, dragMarker_ = -1;
  float sliceSens_ = 0.8f, zoomH_ = 1.f, zoomV_ = 1.f, viewStart_ = 0.f;
  bool chromatic_ = true, playToEnd_ = true, showZones_ = false;
  std::shared_ptr<const AudioBuffer> sliceSource_;
  double sliceRate_ = 48000.0;
  std::vector<std::int64_t> snapCuts_;
  const AudioBuffer* snapFor_ = nullptr;
  void samplerReslice(instruments::Sampler* s);
  void samplerRemapKeys(instruments::Sampler* s);
  void samplerSetMode(instruments::Sampler* s, instruments::SamplerMode m);
  void drawZoneWindow(instruments::Sampler* s);

  // immersive
  immersive::SpeakerLayout layout_ = immersive::makeLayout("7.1.4");
  std::string layoutName_ = "7.1.4";
  std::unique_ptr<immersive::ObjectRenderer> panner_;
  std::map<session::TrackId, ObjectPos> objects_;
  std::string admPath_ = "mix_adm.wav";
  std::string loudnessText_;
};

}  // namespace wezt::ui
