// Pitch Editor: note-level pitch editing of one monophonic clip (see music/note_edit.h).
#include <cstdlib>
#include <algorithm>
#include <iterator>
#include <cmath>
#include <fstream>
#include <sstream>

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include "ui/app.h"
#include "ui/style.h"

#define WEZT_PAUSED(body) do { const bool _was = deviceRunning_; if (_was) device_->stop(); body; std::string _e; if (_was) device_->start(&_e); } while (0)

namespace wezt::ui {

int App::pitchEditorAnalyze() {
  pitchNotes_.clear(); pitchCsvWarnings_.clear();
  pitchClipTrack_ = selTrack_; pitchClipId_ = selClip_;
  session::Track* t = session_->track(selTrack_);
  if (!t || selClip_ < 0) { setStatus("Select an audio clip first"); return 0; }
  for (const auto& c : t->source->playlist()) if (c.id == selClip_ && c.audio) {
    const std::int64_t avail = static_cast<std::int64_t>(c.audio->frames);
    const std::int64_t from = std::clamp<std::int64_t>(c.offset, 0, avail), to = std::clamp<std::int64_t>(c.offset + c.length, from, avail);
    if (to - from < 512) { setStatus("The clip is too short"); return 0; }
    AudioBuffer buf(1, static_cast<std::size_t>(to - from));
    for (std::size_t i = 0; i < buf.frames; ++i) {
      float s = 0.f;
      for (std::size_t ch = 0; ch < c.audio->channels; ++ch) s += c.audio->channel(ch)[from + static_cast<std::int64_t>(i)];
      buf.channel(0)[i] = s / static_cast<float>(c.audio->channels);
    }
    pitchNotes_ = music::detectPitchNotes(buf, session_->sampleRate());
    pitchOffsetFrames_ = from;
    pitchLen_ = buf.frames; pitchSel_ = -1; pitchMulti_.clear(); pitchAudio_ = buf;
    pitchHist_.clear(); pitchHistPos_ = -1; pitchEditorCommit();
    pitchWave_.assign(512, 0.f);                                         // a coarse waveform for the note view
    for (std::size_t i = 0; i < buf.frames; ++i) { float& w = pitchWave_[i * pitchWave_.size() / buf.frames]; w = std::max(w, std::fabs(buf.channel(0)[i])); }
    setStatus(pitchNotes_.empty() ? "No notes found: this works on one clear voice or instrument at a time" : "Found " + std::to_string(pitchNotes_.size()) + " notes");
    return static_cast<int>(pitchNotes_.size());
  }
  setStatus("Select an audio clip first");
  return 0;
}

namespace {
bool sameNotes(const std::vector<music::PitchNote>& a, const std::vector<music::PitchNote>& b) {
  if (a.size() != b.size()) return false;
  for (std::size_t i = 0; i < a.size(); ++i)
    if (a[i].start != b[i].start || a[i].end != b[i].end || a[i].midi != b[i].midi || a[i].shift != b[i].shift || a[i].straighten != b[i].straighten ||
        a[i].gainDb != b[i].gainDb || a[i].moveFrames != b[i].moveFrames || a[i].lengthRatio != b[i].lengthRatio) return false;
  return true;
}
}  // namespace

void App::pitchEditorCommit() {                       // remember the notes as they are now, if they differ from the last remembered state
  if (pitchHist_.empty()) { pitchHist_.push_back(pitchNotes_); pitchHistPos_ = 0; return; }
  if (sameNotes(pitchNotes_, pitchHist_[static_cast<std::size_t>(pitchHistPos_)])) return;
  pitchHist_.resize(static_cast<std::size_t>(pitchHistPos_) + 1);
  pitchHist_.push_back(pitchNotes_);
  if (pitchHist_.size() > 200) pitchHist_.erase(pitchHist_.begin());
  pitchHistPos_ = static_cast<int>(pitchHist_.size()) - 1;
}
bool App::pitchEditorUndo() {
  pitchEditorCommit();                                // an edit still in progress becomes a step first
  if (pitchHistPos_ <= 0) return false;
  pitchNotes_ = pitchHist_[static_cast<std::size_t>(--pitchHistPos_)];
  for (auto it = pitchMulti_.begin(); it != pitchMulti_.end();) it = *it >= static_cast<int>(pitchNotes_.size()) ? pitchMulti_.erase(it) : std::next(it);
  if (pitchSel_ >= static_cast<int>(pitchNotes_.size())) pitchSel_ = pitchMulti_.empty() ? -1 : *pitchMulti_.rbegin();
  return true;
}
bool App::pitchEditorRedo() {
  if (pitchHistPos_ + 1 >= static_cast<int>(pitchHist_.size())) return false;
  pitchNotes_ = pitchHist_[static_cast<std::size_t>(++pitchHistPos_)];
  for (auto it = pitchMulti_.begin(); it != pitchMulti_.end();) it = *it >= static_cast<int>(pitchNotes_.size()) ? pitchMulti_.erase(it) : std::next(it);
  if (pitchSel_ >= static_cast<int>(pitchNotes_.size())) pitchSel_ = pitchMulti_.empty() ? -1 : *pitchMulti_.rbegin();
  return true;
}

void App::pitchEditorSnap(int root, bool minor, bool chromatic, double strength) {
  // with two or more notes selected only those are snapped; otherwise every note is
  std::vector<music::PitchNote> part;
  std::vector<std::size_t> idx;
  if (pitchMulti_.size() > 1) for (int k : pitchMulti_) if (k >= 0 && k < static_cast<int>(pitchNotes_.size())) { idx.push_back(static_cast<std::size_t>(k)); part.push_back(pitchNotes_[static_cast<std::size_t>(k)]); }
  std::vector<music::PitchNote>& target = idx.empty() ? pitchNotes_ : part;
  if (chromatic) music::snapPitchNotesChromatic(target, strength);
  else music::snapPitchNotes(target, music::Key{root, minor ? music::Mode::Minor : music::Mode::Major}, strength);
  for (std::size_t j = 0; j < idx.size(); ++j) pitchNotes_[idx[j]].shift = part[j].shift;
  pitchEditorCommit();
}

std::vector<std::size_t> App::pitchTargets(std::size_t i) const {
  std::vector<std::size_t> v;
  if (i >= pitchNotes_.size()) return v;
  if (pitchMulti_.size() > 1 && pitchMulti_.count(static_cast<int>(i))) { for (int k : pitchMulti_) if (k >= 0 && k < static_cast<int>(pitchNotes_.size())) v.push_back(static_cast<std::size_t>(k)); }
  else v.push_back(i);
  return v;
}

void App::pitchSelect(int i, bool additive) {
  if (i < 0 || i >= static_cast<int>(pitchNotes_.size())) { if (!additive) { pitchMulti_.clear(); pitchSel_ = -1; } return; }
  if (additive) {
    if (pitchMulti_.count(i)) { pitchMulti_.erase(i); pitchSel_ = pitchMulti_.empty() ? -1 : *pitchMulti_.rbegin(); }
    else { if (pitchSel_ >= 0) pitchMulti_.insert(pitchSel_); pitchMulti_.insert(i); pitchSel_ = i; }
  } else { pitchMulti_ = {i}; pitchSel_ = i; }
}

void App::pitchSelectBox(double f0, double f1, double m0, double m1, bool additive) {
  if (f0 > f1) std::swap(f0, f1);
  if (m0 > m1) std::swap(m0, m1);
  std::set<int> hit;
  for (std::size_t i = 0; i < pitchNotes_.size(); ++i) {                    // a note counts when its drawn bar (where it is now) touches the box
    const auto& n = pitchNotes_[i];
    const double a = static_cast<double>(n.start) + static_cast<double>(n.moveFrames), b = static_cast<double>(n.end) + static_cast<double>(n.moveFrames), m = n.targetMidi();
    if (b >= f0 && a <= f1 && m + 0.5 >= m0 && m - 0.5 <= m1) hit.insert(static_cast<int>(i));
  }
  if (additive) { for (int k : pitchMulti_) hit.insert(k); }
  pitchMulti_ = hit;
  pitchSel_ = hit.empty() ? -1 : *hit.rbegin();
}

static int selectIdx(std::set<int>& multi, int& sel, const std::vector<std::size_t>& idx, bool additive) {
  if (!additive) multi.clear();
  for (std::size_t i : idx) multi.insert(static_cast<int>(i));
  if (!idx.empty() || !additive) sel = multi.empty() ? -1 : *multi.rbegin();
  return static_cast<int>(idx.size());
}

int App::pitchSelectTimeRange(double fromS, double toS, bool additive) {
  if (toS < fromS) std::swap(fromS, toS);
  return selectIdx(pitchMulti_, pitchSel_, music::notesInTimeRange(pitchNotes_, session_->sampleRate(), fromS, toS), additive);
}

int App::pitchSelectPitchRange(double lo, double hi, bool additive) {
  if (hi < lo) std::swap(lo, hi);
  return selectIdx(pitchMulti_, pitchSel_, music::notesInPitchRange(pitchNotes_, lo, hi), additive);
}

int App::pitchSelectPitchText(const std::string& lo, const std::string& hi, bool additive) {
  const double inf = 1e18;
  double a = -inf, b = inf;
  if (!lo.empty() && !music::parseNoteName(lo, a)) { setStatus("\"" + lo + "\" is not a note: use a name like C5 or Bb3, or a MIDI number"); return -1; }
  if (!hi.empty() && !music::parseNoteName(hi, b)) { setStatus("\"" + hi + "\" is not a note: use a name like C5 or Bb3, or a MIDI number"); return -1; }
  const int n = pitchSelectPitchRange(a, b, additive);
  setStatus(std::to_string(n) + " note(s) selected");
  return n;
}

int App::pitchSelectWhere(double fromS, double toS, const std::string& lo, const std::string& hi, int state, bool additive) {
  const double inf = 1e18;
  double a = -inf, b = inf;
  if (!lo.empty() && !music::parseNoteName(lo, a)) { setStatus("\"" + lo + "\" is not a note: use a name like C5 or Bb3, or a MIDI number"); return -1; }
  if (!hi.empty() && !music::parseNoteName(hi, b)) { setStatus("\"" + hi + "\" is not a note: use a name like C5 or Bb3, or a MIDI number"); return -1; }
  if (toS < fromS) std::swap(fromS, toS);
  if (b < a) std::swap(a, b);
  const auto byTime = music::notesInTimeRange(pitchNotes_, session_->sampleRate(), fromS, toS), byPitch = music::notesInPitchRange(pitchNotes_, a, b);
  std::vector<std::size_t> hit;
  std::set_intersection(byTime.begin(), byTime.end(), byPitch.begin(), byPitch.end(), std::back_inserter(hit));
  if (state == 1 || state == 2) {
    const auto byState = music::notesByEditState(pitchNotes_, state == 1);
    std::vector<std::size_t> both;
    std::set_intersection(hit.begin(), hit.end(), byState.begin(), byState.end(), std::back_inserter(both));
    hit = std::move(both);
  }
  const int n = selectIdx(pitchMulti_, pitchSel_, hit, additive);
  setStatus(std::to_string(n) + " note(s) selected");
  return n;
}

bool App::pitchSaveSelection(const std::string& name) {
  if (name.empty()) { setStatus("Give the selection a name"); return false; }
  if (pitchMulti_.empty() || pitchNotes_.empty()) { setStatus("Select some notes first"); return false; }
  const std::vector<std::size_t> chosen(pitchMulti_.begin(), pitchMulti_.end());
  const auto spans = music::spansOfNotes(pitchNotes_, chosen, pitchOffsetFrames_);
  if (spans.empty() || !session_->setClipNoteSet(pitchClipTrack_, pitchClipId_, name, spans)) { setStatus("Could not save the selection (is the analyzed clip still there?)"); return false; }
  setStatus("Saved " + std::to_string(pitchMulti_.size()) + " note(s) as \"" + name + "\"");
  return true;
}

int App::pitchRecallSelection(const std::string& name, bool additive) {
  const auto sets = session_->clipNoteSets(pitchClipTrack_, pitchClipId_);
  const auto it = sets.find(name);
  if (it == sets.end()) { setStatus("No saved selection called \"" + name + "\""); return -1; }
  return selectIdx(pitchMulti_, pitchSel_, music::notesInSpans(pitchNotes_, it->second, pitchOffsetFrames_), additive);
}

bool App::pitchDeleteSelection(const std::string& name) {
  if (!session_->clipNoteSets(pitchClipTrack_, pitchClipId_).count(name)) return false;
  return session_->setClipNoteSet(pitchClipTrack_, pitchClipId_, name, {});
}

std::vector<std::string> App::pitchSavedSelections() const {
  std::vector<std::string> r;
  return session_->clipNoteSetNames(pitchClipTrack_, pitchClipId_);
}

bool App::pitchRenameSelection(const std::string& from, const std::string& to) {
  if (!session_->renameClipNoteSet(pitchClipTrack_, pitchClipId_, from, to)) { setStatus(to.empty() ? "Give the selection a new name" : "Could not rename: \"" + to + "\" is taken or the selection is gone"); return false; }
  setStatus("Renamed to \"" + to + "\"");
  return true;
}

bool App::pitchMoveSelection(const std::string& name, int step) {
  const auto names = session_->clipNoteSetNames(pitchClipTrack_, pitchClipId_);
  const auto it = std::find(names.begin(), names.end(), name);
  if (it == names.end()) return false;
  const long pos = static_cast<long>(it - names.begin()) + step;
  if (pos < 0 || pos >= static_cast<long>(names.size())) return false;
  return session_->moveClipNoteSet(pitchClipTrack_, pitchClipId_, name, static_cast<std::size_t>(pos));
}

std::vector<std::string> App::pitchSelectionLabels() const {
  const auto sets = session_->clipNoteSets(pitchClipTrack_, pitchClipId_);
  std::vector<std::pair<std::string, std::vector<music::NoteSpan>>> ordered;
  for (const auto& nm : session_->clipNoteSetNames(pitchClipTrack_, pitchClipId_)) if (sets.count(nm)) ordered.emplace_back(nm, sets.at(nm));
  return music::selectionLabels(pitchNotes_, ordered, pitchOffsetFrames_);
}

std::set<int> App::pitchSavedNotes(const std::string& name) const {
  std::set<int> r;
  const auto sets = session_->clipNoteSets(pitchClipTrack_, pitchClipId_);
  const auto it = sets.find(name);
  if (it != sets.end()) for (std::size_t i : music::notesInSpans(pitchNotes_, it->second, pitchOffsetFrames_)) r.insert(static_cast<int>(i));
  return r;
}

void App::pitchSelectAll() {
  pitchMulti_.clear();
  for (std::size_t i = 0; i < pitchNotes_.size(); ++i) pitchMulti_.insert(static_cast<int>(i));
  pitchSel_ = pitchMulti_.empty() ? -1 : *pitchMulti_.rbegin();
}

void App::pitchInvertSelection() {
  std::set<int> now;
  for (std::size_t i = 0; i < pitchNotes_.size(); ++i) if (!pitchMulti_.count(static_cast<int>(i))) now.insert(static_cast<int>(i));
  pitchMulti_ = now;
  pitchSel_ = pitchMulti_.empty() ? -1 : *pitchMulti_.rbegin();
}

bool App::pitchCopyEdits(std::size_t i) {
  if (i >= pitchNotes_.size()) return false;
  const auto& n = pitchNotes_[i];
  pitchClip_ = {n.shift, n.straighten, n.gainDb, n.lengthRatio};
  pitchClipValid_ = true;
  return true;
}

int App::pitchPasteEdits() {                                              // onto every selected note; time position is not copied
  if (!pitchClipValid_ || pitchMulti_.empty()) return 0;
  int n = 0;
  for (int k : pitchMulti_) if (k >= 0 && k < static_cast<int>(pitchNotes_.size())) {
    auto& t = pitchNotes_[static_cast<std::size_t>(k)];
    t.shift = pitchClip_[0]; t.straighten = pitchClip_[1]; t.gainDb = pitchClip_[2]; t.lengthRatio = pitchClip_[3];
    ++n;
  }
  if (n) pitchEditorCommit();
  return n;
}

void App::pitchEditorDrag(std::size_t i, double dSeconds, double dSemitones, bool snapSemitone) {   // moves the whole selection when note i is part of it
  const double rate = session_->sampleRate();
  for (std::size_t k : pitchTargets(i)) {
    auto& n = pitchNotes_[k];
    double target = n.midi + n.shift + dSemitones;
    if (snapSemitone) target = std::round(target);
    n.shift = std::clamp(target - n.midi, -24.0, 24.0);
    const long long lo = -static_cast<long long>(n.start), hi = static_cast<long long>(pitchLen_) - static_cast<long long>(n.end);
    n.moveFrames = std::clamp(n.moveFrames + static_cast<long long>(std::llround(dSeconds * rate)), lo, std::max(lo, hi));
  }
}

bool App::pitchEditorSplit(std::size_t i, long long atFrame) {
  if (i >= pitchNotes_.size()) return false;
  if (atFrame < 0) atFrame = static_cast<long long>((pitchNotes_[i].start + pitchNotes_[i].end) / 2);
  if (!music::splitPitchNote(pitchNotes_, i, static_cast<std::size_t>(atFrame), pitchAudio_, session_->sampleRate())) { setStatus("The cut must be inside the note, not at its very edge"); return false; }
  pitchSelect(static_cast<int>(i), false);
  pitchEditorCommit();
  return true;
}
bool App::pitchEditorMerge(std::size_t i) {
  if (!music::mergePitchNotes(pitchNotes_, i, pitchAudio_, session_->sampleRate())) { setStatus("There is no next note to join"); return false; }
  pitchSelect(static_cast<int>(i), false);
  pitchEditorCommit();
  return true;
}

void App::pitchEditorSetLevel(std::size_t i, double db) {   // a selection keeps its relative levels: every selected note moves by the same number of dB
  if (i >= pitchNotes_.size() || !std::isfinite(db)) return;
  const double delta = std::clamp(db, -24.0, 12.0) - pitchNotes_[i].gainDb;
  for (std::size_t k : pitchTargets(i)) pitchNotes_[k].gainDb = std::clamp(pitchNotes_[k].gainDb + delta, -24.0, 12.0);
}

void App::pitchEditorResetNote(std::size_t i) {
  for (std::size_t k : pitchTargets(i)) { auto& n = pitchNotes_[k]; n.shift = 0; n.straighten = 0; n.gainDb = 0; n.moveFrames = 0; n.lengthRatio = 1.0; }
  pitchEditorCommit();
}

bool App::pitchHandleKey(int key, bool ctrl, bool shift) {
  if (pitchNotes_.empty()) return false;
  if (ctrl && key == ImGuiKey_Z) return shift ? pitchEditorRedo() || true : pitchEditorUndo() || true;
  if (ctrl && key == ImGuiKey_Y) { pitchEditorRedo(); return true; }
  if (ctrl && key == ImGuiKey_A) { pitchSelectAll(); return true; }
  if (ctrl && key == ImGuiKey_C && pitchSel_ >= 0) return pitchCopyEdits(static_cast<std::size_t>(pitchSel_)) || true;
  if (ctrl && key == ImGuiKey_V) return pitchPasteEdits() > 0;
  if (!ctrl && (key == ImGuiKey_Delete || key == ImGuiKey_Backspace) && pitchSel_ >= 0) { pitchEditorResetNote(static_cast<std::size_t>(pitchSel_)); return true; }
  return false;
}

bool App::pitchKeysActive() const { return !pitchNotes_.empty() && ImGui::GetFrameCount() - pitchFocusFrame_ <= 1; }

void App::pitchEditorReset() { for (auto& n : pitchNotes_) { n.shift = 0; n.straighten = 0; n.gainDb = 0; n.moveFrames = 0; n.lengthRatio = 1.0; } pitchEditorCommit(); }

std::vector<std::pair<std::string, int>> App::selectedClipPitchSelections() const {
  std::vector<std::pair<std::string, int>> r;
  if (selClip_ < 0) return r;
  const auto sets = session_->clipNoteSets(selTrack_, selClip_);
  for (const auto& nm : session_->clipNoteSetNames(selTrack_, selClip_)) { const auto it = sets.find(nm); if (it != sets.end()) r.emplace_back(nm, static_cast<int>(it->second.size())); }
  return r;
}

bool App::renameSelectedClipSelection(const std::string& from, const std::string& to) {
  if (selClip_ < 0 || !session_->renameClipNoteSet(selTrack_, selClip_, from, to)) { setStatus(to.empty() ? "Give the selection a new name" : "Could not rename: \"" + to + "\" is taken or the selection is gone"); return false; }
  setStatus("Renamed to \"" + to + "\"");
  return true;
}

bool App::deleteSelectedClipSelection(const std::string& name) {
  if (selClip_ < 0 || !session_->clipNoteSets(selTrack_, selClip_).count(name) || !session_->setClipNoteSet(selTrack_, selClip_, name, {})) return false;
  setStatus("Deleted the selection \"" + name + "\"");
  return true;
}

std::vector<App::SelectionBand> App::clipSelectionBands(const session::Clip& c) {
  std::vector<SelectionBand> r;
  int group = 0;
  for (const auto& nm : c.noteSetOrder) {
    const auto it = c.noteSets.find(nm);
    if (it == c.noteSets.end()) continue;
    const bool hidden = c.noteSetHidden.count(nm) > 0;   // a hidden group draws nothing and cannot be clicked, but keeps its row and number
    const auto col = c.noteSetColor.find(nm);
    const int color = col == c.noteSetColor.end() ? group : col->second;
    if (!hidden) for (const auto& sp : it->second) {
      const std::int64_t a = std::max(c.start, c.start + sp.first - c.offset), b = std::min(c.start + c.length, c.start + sp.second - c.offset);
      if (b > a) r.push_back({group % kBandRows, a, b, color, group});
    }
    ++group;
  }
  return r;
}

unsigned App::selectionBandColor(int colorNumber) {
  static const ImU32 kBand[kBandColors] = {IM_COL32(255, 196, 60, 220), IM_COL32(90, 200, 255, 220), IM_COL32(255, 110, 150, 220), IM_COL32(130, 230, 130, 220),
                                           IM_COL32(190, 140, 255, 220), IM_COL32(255, 150, 70, 220), IM_COL32(60, 220, 200, 220), IM_COL32(230, 90, 90, 220),
                                           IM_COL32(170, 200, 60, 220), IM_COL32(110, 130, 255, 220), IM_COL32(240, 160, 210, 220), IM_COL32(200, 200, 200, 220)};
  return kBand[(colorNumber % kBandColors + kBandColors) % kBandColors];
}

static const std::string* groupNameAt(const session::Clip& c, std::int64_t frame, int row, int* spans) {
  // the last-listed group whose bar on this row covers the frame (it is drawn on top of earlier ones)
  const auto bands = App::clipSelectionBands(c);
  int best = -1;
  for (const auto& bd : bands) if (bd.row == row && frame >= bd.start && frame < bd.end) best = std::max(best, bd.group);
  if (best < 0) return nullptr;
  int k = 0;
  for (const auto& nm : c.noteSetOrder) {
    const auto it = c.noteSets.find(nm);
    if (it == c.noteSets.end()) continue;
    if (k++ == best) { if (spans) *spans = static_cast<int>(it->second.size()); return &nm; }
  }
  return nullptr;
}

std::string App::selectionAtBand(const session::Clip& c, std::int64_t frame, int row) {
  if (row < 0 || row >= kBandRows) return {};
  const std::string* n = groupNameAt(c, frame, row, nullptr);
  return n ? *n : std::string();
}

std::string App::selectionBandTip(const session::Clip& c, std::int64_t frame, int row) {
  if (row < 0 || row >= kBandRows) return {};
  int spans = 0;
  const std::string* n = groupNameAt(c, frame, row, &spans);
  return n ? *n + "  (" + std::to_string(spans) + (spans == 1 ? " note)" : " notes)") : std::string();
}

int App::selectionBandRowAt(float laneTopY, float laneH, float y, float rowH) {
  // the drawing puts row k's bar at [y1 - rowH, y1], y1 = lane bottom - 7 - k * (rowH + 1)
  const float bottom = laneTopY + laneH - 7.f;
  for (int k = 0; k < kBandRows; ++k) { const float y1 = bottom - static_cast<float>(k) * (rowH + 1.f); if (y >= y1 - rowH - 1.f && y <= y1 + 1.f) return k; }
  return -1;
}

bool App::setSelectedClipSelectionColor(const std::string& name, int n) { return selClip_ >= 0 && session_->setClipNoteSetColor(selTrack_, selClip_, name, n); }
bool App::setSelectedClipSelectionHidden(const std::string& name, bool hidden) { return selClip_ >= 0 && session_->setClipNoteSetHidden(selTrack_, selClip_, name, hidden); }
bool App::selectedClipSelectionHidden(const std::string& name) const { return selClip_ >= 0 && session_->clipNoteSetHidden(selTrack_, selClip_, name); }
bool App::pitchSetSelectionColor(const std::string& name, int n) { return session_->setClipNoteSetColor(pitchClipTrack_, pitchClipId_, name, n); }
bool App::pitchSetSelectionHidden(const std::string& name, bool hidden) { return session_->setClipNoteSetHidden(pitchClipTrack_, pitchClipId_, name, hidden); }
bool App::pitchSelectionHidden(const std::string& name) const { return session_->clipNoteSetHidden(pitchClipTrack_, pitchClipId_, name); }

bool App::trackHasPitchSelections(session::TrackId id) const {
  const session::Track* t = session_->track(id);
  if (!t) return false;
  for (const auto& c : t->source->playlist()) if (!c.noteSets.empty()) return true;
  return false;
}

void App::saveStepSettings() {
  session_->setProjectSetting("pitchstep.wrap", pitchStepWrap_ ? "1" : "");
  session_->setProjectSetting("pitchstep.loop", pitchStepLoop_ ? "1" : "");
  session_->setProjectSetting("pitchstep.pad", pitchStepPadMs_ > 0 ? std::to_string(pitchStepPadMs_) : "");
}

void App::loadStepSettings() {
  pitchStepWrap_ = session_->projectSetting("pitchstep.wrap") == "1";
  pitchStepLoop_ = session_->projectSetting("pitchstep.loop") == "1";
  pitchStepPadMs_ = std::clamp(static_cast<int>(std::strtol(session_->projectSetting("pitchstep.pad", "0").c_str(), nullptr, 10)), 0, 2000);
}

bool App::stepPitchSelection(int dir) {
  const session::Track* tr = session_->track(selTrack_);
  if (!tr) { setStatus("Select a track first"); return false; }
  struct Hit { std::int64_t at, end; int clip; std::string name; };
  std::vector<Hit> hits;
  for (const auto& c : tr->source->playlist())
    for (const auto& kv : c.noteSets) {
      if (kv.second.empty()) continue;
      const auto first = *std::min_element(kv.second.begin(), kv.second.end());
      const std::int64_t a = std::max(c.start, c.start + first.first - c.offset);
      std::int64_t lastEnd = first.second;
      for (const auto& sp : kv.second) lastEnd = std::max(lastEnd, sp.second);   // the loop spans the whole group: first note start to last note end
      hits.push_back({a, std::max(a + 1, std::min(c.start + c.length, c.start + lastEnd - c.offset)), c.id, kv.first});
    }
  std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.at < b.at; });
  const std::int64_t now = engine_->transport().position();
  const Hit* pick = nullptr;
  if (dir > 0) { for (const auto& h : hits) if (h.at > now) { pick = &h; break; } }
  else for (const auto& h : hits) if (h.at < now) pick = &h;
  if (!pick && !hits.empty() && pitchStepWrap_) pick = dir > 0 ? &hits.front() : &hits.back();   // wrap around to the other end
  if (!pick) { setStatus(hits.empty() ? "This track has no saved selections" : dir > 0 ? "No later selection on this track" : "No earlier selection on this track"); return false; }
  selClip_ = pick->clip;
  if (pitchStepLoop_) {   // loop playback over the whole group, with the optional lead-in and tail so it is heard in context
    const auto pad = static_cast<std::int64_t>(pitchStepPadMs_ * 0.001 * session_->sampleRate());
    engine_->transport().setLoop(std::max<std::int64_t>(0, pick->at - pad), pick->end + pad);
  }
  setStatus("Selection \"" + pick->name + "\"");
  return pitchFocusSelection(selTrack_, pick->clip, pick->name);
}

bool App::pitchFocusSelection(session::TrackId t, int clipId, const std::string& name) {
  const session::Track* tr = session_->track(t);
  if (!tr) return false;
  for (const auto& c : tr->source->playlist()) {
    if (c.id != clipId) continue;
    const auto it = c.noteSets.find(name);
    if (it == c.noteSets.end() || it->second.empty()) return false;
    const auto first = *std::min_element(it->second.begin(), it->second.end());
    const std::int64_t a = std::max(c.start, c.start + first.first - c.offset);
    const std::int64_t len = std::max<std::int64_t>(1, first.second - first.first);
    framesPerPixel_ = std::clamp(static_cast<float>(len) / 300.f, 2.f, 200000.f);   // the note fills about 300 px
    scrollFrames_ = std::max(0.0, static_cast<double>(a) - 100.0 * static_cast<double>(framesPerPixel_));
    engine_->transport().locate(a);
    return true;
  }
  return false;
}

std::string App::pitchSelectionsSummary() const {
  std::string r;
  for (const auto id : session_->trackIds()) {
    const session::Track* tr = session_->track(id);
    if (!tr) continue;
    for (const auto& c : tr->source->playlist()) {
      if (c.noteSets.empty()) continue;
      r += tr->name + (c.name.empty() ? "" : " / " + c.name) + ": ";
      bool f = true;
      for (const auto& nm : c.noteSetOrder) {
        const auto it = c.noteSets.find(nm);
        if (it == c.noteSets.end()) continue;
        r += (f ? "" : ", ") + nm + " (" + std::to_string(it->second.size()) + ")"; f = false;
      }
      r += ". ";
    }
  }
  return r.empty() ? "You have no saved Pitch Editor selections yet. Select notes in the Pitch Editor and use Save selection." : "Saved selections: " + r;
}

int App::trackPitchSelectionCount(session::TrackId id) const {
  const session::Track* t = session_->track(id);
  int n = 0;
  if (t) for (const auto& c : t->source->playlist()) n += static_cast<int>(c.noteSets.size());
  return n;
}

bool App::pitchOpenSelectionOn(session::TrackId t, int clipId, const std::string& name) {
  const session::Track* tr = session_->track(t);
  if (!tr) return false;
  bool has = false;
  for (const auto& c : tr->source->playlist()) if (c.id == clipId && c.noteSets.count(name)) has = true;
  if (!has) return false;
  selTrack_ = t; selClip_ = clipId;
  return pitchOpenSelection(name);
}

void App::drawPitchSelectionList(session::TrackId t) {
  const session::Track* tr = session_->track(t);
  ImGui::TextDisabled("Pitch selections");
  if (!tr || trackPitchSelectionCount(t) == 0) { ImGui::TextDisabled("none saved"); return; }
  for (const auto& c : tr->source->playlist()) {
    if (c.noteSets.empty()) continue;
    ImGui::TextUnformatted(c.name.empty() ? "clip" : c.name.c_str());
    for (const auto& nm : c.noteSetOrder) {
      const auto it = c.noteSets.find(nm);
      if (it == c.noteSets.end()) continue;
      const auto col = c.noteSetColor.find(nm);
      ImGui::PushID(c.id * 1000 + static_cast<int>(std::hash<std::string>{}(nm) % 997));
      const ImVec2 p = ImGui::GetCursorScreenPos();
      ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(p.x + 2.f, p.y + 3.f), ImVec2(p.x + 10.f, p.y + 13.f), selectionBandColor(col == c.noteSetColor.end() ? 0 : col->second));
      ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 16.f);
      const std::string label = nm + "  (" + std::to_string(it->second.size()) + (it->second.size() == 1 ? " note)" : " notes)");
      if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_NoAutoClosePopups)) {   // click opens it; a double-click also zooms to its first note
        pitchOpenSelectionOn(t, c.id, nm);
        if (ImGui::IsMouseDoubleClicked(0)) { pitchFocusSelection(t, c.id, nm); ImGui::CloseCurrentPopup(); }
      }
      ImGui::PopID();
    }
  }
}

int App::drawColorChoice(int current) {
  int picked = -1;
  const float side = ImGui::GetFrameHeight() * 0.7f;
  for (int i = 0; i < kBandColors; ++i) {
    ImGui::PushID(i);
    if (ImGui::ColorButton("##c", ImGui::ColorConvertU32ToFloat4(selectionBandColor(i)), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop | ImGuiColorEditFlags_NoPicker, ImVec2(side, side))) picked = i;
    if (i == current % kBandColors) { const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax(); ImGui::GetWindowDrawList()->AddRect(a, b, IM_COL32(255, 255, 255, 255), 0.f, 0, 2.f); }   // the colour in use
    ImGui::PopID();
    if (i % (kBandColors / 2) != kBandColors / 2 - 1) ImGui::SameLine(0.f, 3.f);
  }
  return picked;
}

int App::selectionColorOfSelectedClip(const std::string& name) const { return selClip_ < 0 ? -1 : session_->clipNoteSetColor(selTrack_, selClip_, name); }
int App::pitchSelectionColor(const std::string& name) const { return session_->clipNoteSetColor(pitchClipTrack_, pitchClipId_, name); }

bool App::pitchOpenSelection(const std::string& name) {
  if (!editPitchOfSelection()) return false;     // analyzes the selected clip (and says why when it cannot)
  return pitchRecallSelection(name) >= 0;
}

bool App::editPitchOfSelection() {
  if (selClip_ < 0) { setStatus("Select an audio clip first"); return false; }
  openExtension("pitch");
  return pitchEditorAnalyze() > 0;
}

bool App::previewPitchEdit(bool on) {
  stemStopPreview();
  if (!on) return true;
  if (pitchNotes_.empty() || pitchAudio_.frames == 0) { setStatus("Analyze a clip first"); return false; }
  const AudioBuffer b = music::applyPitchNotes(pitchAudio_, session_->sampleRate(), pitchNotes_);   // the edited clip as mono, on a throwaway track
  std::string err;
  bool ok = false;
  session::TrackId id = -1;
  WEZT_PAUSED({
    id = session_->addTrack("Pitch preview", false, {0, 1});
    ok = id >= 0 && session_->addBufferClip(id, "pitch_preview", b, 0, &err) > 0;
  });
  if (!ok) { if (id >= 0) session_->removeTrack(id); setStatus("Preview: " + err); return false; }
  session_->setSolo(id, true);
  stemPreviewTrack_ = id; stemPreviewIdx_ = 96;
  engine_->transport().locate(0);
  engine_->transport().play();
  return true;
}

bool App::pitchEditorApply() {
  if (pitchNotes_.empty() || pitchClipId_ < 0) { setStatus("Analyze a clip first"); return false; }
  bool any = false;
  for (const auto& n : pitchNotes_) if (std::fabs(n.shift) >= 0.005 || n.straighten > 0 || std::fabs(n.gainDb) >= 0.005 || n.moveFrames != 0 || std::fabs(n.lengthRatio - 1.0) > 1e-3) any = true;
  if (!any) { setStatus("No note has been changed"); return false; }
  const auto notes = pitchNotes_;
  session::Track* t0 = session_->track(pitchClipTrack_);
  if (!t0) { setStatus("The track is gone"); return false; }
  const std::vector<session::Clip> before = t0->source->playlist();
  std::string err;
  bool ok = false;
  WEZT_PAUSED(ok = session_->processClip(pitchClipTrack_, pitchClipId_, "pitch", [&](AudioBuffer& b, double rate, std::string*) { b = music::applyPitchNotes(b, rate, notes); return true; }, &err));
  if (!ok) { setStatus("Pitch edit: " + err); return false; }
  {
    const session::TrackId tid = pitchClipTrack_;
    const std::vector<session::Clip> after = session_->track(tid)->source->playlist();
    edit::UndoStep st;
    st.label = "Pitch edit";
    auto restore = [this, tid](const std::vector<session::Clip>& list) { if (session::Track* t = session_->track(tid)) t->source->setPlaylist(list); };
    st.undo = [restore, before] { restore(before); };
    st.redo = [restore, after] { restore(after); };
    undo_.record(std::move(st));
  }
  setStatus("Pitch edit applied; the original file is untouched");
  pitchNotes_.clear(); pitchHist_.clear(); pitchHistPos_ = -1;
  return true;
}

bool App::pitchEditorExportCsv(const std::string& path, bool onlyEdited) {
  if (pitchNotes_.empty()) { setStatus("Analyze a clip first"); return false; }
  if (path.empty()) { setStatus("Give a file name for the edit list"); return false; }
  const auto labels = pitchSelectionLabels();
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  if (!f || !(f << music::pitchEditsToCsv(pitchNotes_, session_->sampleRate(), onlyEdited, &labels)).flush()) { setStatus("Could not write " + path); return false; }
  setStatus("Wrote the edit list to " + path);
  return true;
}

bool App::pitchEditorImportCsv(const std::string& path) {
  if (pitchNotes_.empty()) { setStatus("Analyze a clip first"); return false; }
  std::ifstream f(path, std::ios::binary);
  if (!f) { setStatus("Could not read " + path); return false; }
  std::ostringstream ss; ss << f.rdbuf();
  std::string e;
  auto notes = pitchNotes_;
  std::vector<std::string> warn;
  if (!music::pitchEditsFromCsv(ss.str(), session_->sampleRate(), notes, &e, &warn)) { setStatus(e); return false; }
  pitchNotes_ = std::move(notes);
  pitchEditorCommit();
  pitchCsvWarnings_ = warn;
  setStatus(warn.empty() ? "Loaded the edit list from " + path : "Loaded the edit list, but it may belong to another clip: " + warn[0]);
  return true;
}

int App::pitchImportSelectionsFromCsv(const std::string& path) {
  if (pitchNotes_.empty()) { setStatus("Analyze a clip first"); return -1; }
  std::ifstream f(path, std::ios::binary);
  if (!f) { setStatus("Could not read " + path); return -1; }
  std::ostringstream ss; ss << f.rdbuf();
  const auto sets = music::selectionsFromCsv(ss.str(), pitchNotes_, pitchOffsetFrames_);
  if (sets.empty()) { setStatus("The edit list names no selections (its last column, selection, is empty or missing)"); return -1; }
  const auto have = session_->clipNoteSets(pitchClipTrack_, pitchClipId_);
  int added = 0, skipped = 0;
  for (const auto& [nm, spans] : sets) { if (have.count(nm)) { ++skipped; continue; } if (session_->setClipNoteSet(pitchClipTrack_, pitchClipId_, nm, spans)) ++added; }
  setStatus(std::to_string(added) + " selection(s) added" + (skipped ? ", " + std::to_string(skipped) + " kept as they were (name already exists)" : std::string()));
  return added;
}

bool App::pitchCopySelectionToSelectedClip(const std::string& name) {
  if (selClip_ < 0 || (selTrack_ == pitchClipTrack_ && selClip_ == pitchClipId_)) { setStatus("Select another clip in the edit view to copy to"); return false; }
  if (!session_->copyClipNoteSet(pitchClipTrack_, pitchClipId_, name, selTrack_, selClip_)) { setStatus("Could not copy: that clip already has a selection of this name, or the notes do not overlap it on the timeline"); return false; }
  setStatus("Copied \"" + name + "\" to the selected clip; analyze it to see the notes");
  return true;
}

void App::drawPitchEditor() {
  const std::set<int> hover = pitchHover_;   // set by last frame's button hover; the buttons are drawn after the note view
  pitchHover_.clear();
  ImGui::TextWrapped("Edits single notes of a monophonic clip (one voice or instrument at a time): pitch, drift and vibrato, level, position in time and length. Select a clip, press Analyze, edit, then Apply. A new file is written; the original stays.");
  if (ImGui::Button("Analyze selected clip")) pitchEditorAnalyze();
  int& root = pitchKeyRoot_; bool& minor = pitchKeyMinor_; static float strength = 1.f;
  static const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  ImGui::SetNextItemWidth(60);
  if (ImGui::BeginCombo("Key", names[root])) { for (int i = 0; i < 12; ++i) if (ImGui::Selectable(names[i], i == root)) root = i; ImGui::EndCombo(); }
  ImGui::SameLine(); ImGui::Checkbox("minor", &minor);
  ImGui::SameLine(); ImGui::SetNextItemWidth(100); ImGui::SliderFloat("strength", &strength, 0.f, 1.f, "%.2f");
  ImGui::BeginDisabled(pitchNotes_.empty());
  if (ImGui::Button("Snap to key")) pitchEditorSnap(root, minor, false, strength);
  ImGui::SameLine(); if (ImGui::Button("Snap to semitones")) pitchEditorSnap(0, false, true, strength);
  ImGui::SameLine(); if (ImGui::Button("Reset")) pitchEditorReset();
  ImGui::SameLine(); ImGui::BeginDisabled(pitchHistPos_ <= 0); if (ImGui::Button("Undo edit")) pitchEditorUndo(); ImGui::EndDisabled();
  ImGui::SameLine(); ImGui::BeginDisabled(pitchHistPos_ + 1 >= static_cast<int>(pitchHist_.size())); if (ImGui::Button("Redo edit")) pitchEditorRedo(); ImGui::EndDisabled();
  ImGui::SameLine(); ImGui::BeginDisabled(pitchSel_ < 0);
  if (ImGui::Button("Reset note")) pitchEditorResetNote(static_cast<std::size_t>(pitchSel_));
  ImGui::SetItemTooltip("Clears every edit on the selected note (Delete does the same)");
  ImGui::SameLine();
  if (ImGui::Button("Split note")) pitchEditorSplit(static_cast<std::size_t>(pitchSel_));
  ImGui::SetItemTooltip("Cuts the selected note in half; select a note by clicking it in the view");
  ImGui::SameLine(); if (ImGui::Button("Select all")) pitchSelectAll();
  ImGui::SetItemTooltip("Ctrl+A");
  ImGui::SameLine(); if (ImGui::Button("Invert selection")) pitchInvertSelection();
  ImGui::SameLine(); if (ImGui::Button("Copy edits")) pitchCopyEdits(static_cast<std::size_t>(pitchSel_));
  ImGui::SetItemTooltip("Copies the pitch, straighten, level and length edits of the selected note (Ctrl+C)");
  ImGui::SameLine(); ImGui::BeginDisabled(!pitchClipValid_); if (ImGui::Button("Paste edits")) pitchPasteEdits(); ImGui::EndDisabled();
  ImGui::SetItemTooltip("Pastes them onto every selected note (Ctrl+V)");
  ImGui::SameLine(); if (ImGui::Button("Join with next")) pitchEditorMerge(static_cast<std::size_t>(pitchSel_));
  ImGui::EndDisabled();
  ImGui::SameLine(); if (ImGui::Button(stemPreviewing() == 96 ? "Stop preview" : "Preview")) previewPitchEdit(stemPreviewing() != 96);
  ImGui::SetItemTooltip("Plays the edited clip (as mono) on a temporary track; nothing is changed");
  ImGui::SameLine(); if (ImGui::Button("Apply")) pitchEditorApply();
  {  // select by time, pitch and edit state: each button uses only its own fields, "Select matching" uses all of them
    static float fromS = 0.f, toS = 0.f; static std::string lo, hi; static bool add = false; static int state = 0;
    ImGui::SetNextItemWidth(style::px(70.f)); ImGui::InputFloat("from s", &fromS, 0.f, 0.f, "%.2f");
    ImGui::SameLine(); ImGui::SetNextItemWidth(style::px(70.f)); ImGui::InputFloat("to s", &toS, 0.f, 0.f, "%.2f");
    ImGui::SameLine(); ImGui::SetNextItemWidth(style::px(70.f)); ImGui::InputText("lowest note", &lo);
    ImGui::SameLine(); ImGui::SetNextItemWidth(style::px(70.f)); ImGui::InputText("highest note", &hi);
    ImGui::SetNextItemWidth(style::px(130.f)); ImGui::Combo("notes", &state, "any\0edited only\0untouched only\0");
    ImGui::SameLine(); ImGui::Checkbox("add to selection", &add);
    if (ImGui::Button("Select range")) pitchSelectTimeRange(fromS, toS > 0.f ? toS : 1e9, add);
    ImGui::SameLine(); if (ImGui::Button("Select pitches")) pitchSelectPitchText(lo, hi, add);
    ImGui::SameLine(); if (ImGui::Button("Select matching")) pitchSelectWhere(fromS, toS > 0.f ? toS : 1e9, lo, hi, state, add);
    ImGui::SetItemTooltip("Notes that match the time range, the pitch range and the edit state all together (a \"to\" of 0 means the end of the clip)");
  }
  {  // named selections
    static std::string name;
    ImGui::SetNextItemWidth(style::px(120.f)); ImGui::InputText("selection name", &name);
    ImGui::SameLine(); ImGui::BeginDisabled(pitchMulti_.empty() || name.empty()); if (ImGui::Button("Save selection")) pitchSaveSelection(name); ImGui::EndDisabled();
    ImGui::SameLine(); ImGui::TextDisabled("%zu of %zu notes selected", pitchMulti_.size(), pitchNotes_.size());
    std::string drop;
    int rowNo = 0;
    for (const auto& n : pitchSavedSelections()) {
      ImGui::PushID(n.c_str());
      if (const int cn = pitchSelectionColor(n); cn >= 0) {   // the colour of this group's bar on the timeline
        ImGui::ColorButton("##band", ImGui::ColorConvertU32ToFloat4(selectionBandColor(cn)), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop | ImGuiColorEditFlags_NoPicker, ImVec2(ImGui::GetFrameHeight() * 0.6f, ImGui::GetFrameHeight() * 0.6f));
        ImGui::SameLine(0.f, 3.f);
      }
      ++rowNo;
      const auto inSet = pitchSavedNotes(n);
      if (ImGui::SmallButton((n + " (" + std::to_string(inSet.size()) + ")").c_str())) pitchRecallSelection(n, ImGui::GetIO().KeyShift);
      if (ImGui::IsItemHovered()) pitchHover_ = inSet;
      if (ImGui::BeginPopupContextItem("##selmenu")) {   // right-click: rename and reorder
        static std::string renameTo;
        ImGui::TextDisabled("%s", n.c_str());
        ImGui::SetNextItemWidth(style::px(140.f)); ImGui::InputText("new name", &renameTo);
        if (ImGui::Button("Rename") && pitchRenameSelection(n, renameTo)) { renameTo.clear(); ImGui::CloseCurrentPopup(); }
        if (ImGui::Button("Move earlier")) pitchMoveSelection(n, -1);
        ImGui::SameLine(); if (ImGui::Button("Move later")) pitchMoveSelection(n, 1);
        {
          bool shown = !pitchSelectionHidden(n);
          if (ImGui::Checkbox("Show bar on the clip", &shown)) pitchSetSelectionHidden(n, !shown);
          ImGui::TextDisabled("Colour");
          if (const int pick = drawColorChoice(pitchSelectionColor(n)); pick >= 0) pitchSetSelectionColor(n, pick);
        }
        if (ImGui::Button("Copy to selected clip")) pitchCopySelectionToSelectedClip(n);
        ImGui::SetItemTooltip("Copies this selection to the clip selected in the edit view, matching notes by place on the timeline");
        ImGui::EndPopup();
      }
      ImGui::SetItemTooltip("Select these notes (hold Shift to add to the current selection); they are outlined in the note view while you point here. Right-click to rename or reorder.");
      ImGui::SameLine(); if (ImGui::SmallButton("x")) drop = n;
      ImGui::SameLine();
      ImGui::PopID();
    }
    if (!drop.empty()) pitchDeleteSelection(drop);
    ImGui::NewLine();
  }
  ImGui::InputText("Edit list (CSV)", &pitchCsvPath_);
  ImGui::BeginDisabled(pitchNotes_.empty() || pitchCsvPath_.empty());
  if (ImGui::Button("Export edit list")) pitchEditorExportCsv(pitchCsvPath_);
  ImGui::SameLine(); if (ImGui::Button("Export edited notes only")) pitchEditorExportCsv(pitchCsvPath_, true);
  ImGui::SameLine(); if (ImGui::Button("Import edit list")) pitchEditorImportCsv(pitchCsvPath_);
  ImGui::SameLine(); if (ImGui::Button("Import selections")) pitchImportSelectionsFromCsv(pitchCsvPath_);
  ImGui::SetItemTooltip("Recreates the groups named in the list's selection column on this clip (names that exist are kept)");
  ImGui::EndDisabled();
  for (const auto& w : pitchCsvWarnings_) ImGui::TextWrapped("Warning: %s", w.c_str());
  ImGui::BeginDisabled(false);
  ImGui::EndDisabled();
  ImGui::EndDisabled();
  if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) pitchFocusFrame_ = ImGui::GetFrameCount();   // Ctrl+Z, Ctrl+Shift+Z and Delete act here while this window has focus
  if (pitchNotes_.empty()) { ImGui::TextDisabled("No notes yet."); return; }
  struct Commit { App* a; ~Commit() { if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) a->pitchEditorCommit(); } } commitAtEnd{this};   // a drag or slider move becomes one step when the button is released
  const double rate = session_->sampleRate();
  {  // the notes over the clip: drag a note up or down to change its pitch, left or right to move it (hold Shift to snap pitch to semitones)
    const float h = style::px(190.f);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float w = std::max(style::px(200.f), ImGui::GetContentRegionAvail().x);
    ImGui::InvisibleButton("##pnview", ImVec2(w, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + w, p0.y + h), IM_COL32(24, 26, 32, 255));
    const double dur = std::max(1.0, static_cast<double>(pitchLen_));
    double lo = 1e9, hi = -1e9;
    for (const auto& n : pitchNotes_) { lo = std::min({lo, n.midi, n.targetMidi()}); hi = std::max({hi, n.midi, n.targetMidi()}); }
    lo = std::floor(lo) - 2; hi = std::ceil(hi) + 2;
    auto xOf = [&](double frames) { return p0.x + static_cast<float>(frames / dur) * w; };
    auto yOf = [&](double midi) { return p0.y + h - static_cast<float>((midi - lo) / (hi - lo)) * h; };
    const music::Key key{pitchKeyRoot_, pitchKeyMinor_ ? music::Mode::Minor : music::Mode::Major};
    for (int m = static_cast<int>(lo); m < static_cast<int>(hi); ++m) {   // rows of the chosen key: where "Snap to key" will land
      if (!music::pitchInKey(key, m)) continue;
      const bool tonic = ((m - key.root) % 12 + 12) % 12 == 0;
      dl->AddRectFilled(ImVec2(p0.x, yOf(m + 0.5)), ImVec2(p0.x + w, yOf(m - 0.5)), tonic ? IM_COL32(70, 90, 60, 110) : IM_COL32(50, 64, 48, 80));
    }
    for (int m = static_cast<int>(lo); m <= static_cast<int>(hi); ++m) dl->AddLine(ImVec2(p0.x, yOf(m)), ImVec2(p0.x + w, yOf(m)), (m % 12 == 0) ? IM_COL32(70, 74, 86, 255) : IM_COL32(40, 43, 52, 255));
    for (std::size_t i = 0; i < pitchWave_.size(); ++i) {
      const float x = p0.x + static_cast<float>(i) / static_cast<float>(pitchWave_.size()) * w, a = std::min(1.f, pitchWave_[i] * 2.f) * h * 0.25f;
      dl->AddLine(ImVec2(x, p0.y + h - 2 - a), ImVec2(x, p0.y + h - 2), IM_COL32(90, 110, 140, 120));
    }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemActivated()) {                                      // pick the note under the pointer
      int hit = -1;
      for (std::size_t i = 0; i < pitchNotes_.size(); ++i) {
        const auto& n = pitchNotes_[i];
        const float x0 = xOf(static_cast<double>(n.start) + n.moveFrames), x1 = xOf(static_cast<double>(n.end) + n.moveFrames), y = yOf(n.targetMidi());
        if (mouse.x >= x0 && mouse.x <= x1 && std::fabs(mouse.y - y) <= style::px(9.f)) hit = static_cast<int>(i);
      }
      const bool add = ImGui::GetIO().KeyShift || ImGui::GetIO().KeyCtrl;       // Shift or Ctrl adds the note to the selection (or takes it out)
      if (hit >= 0 && !(pitchMulti_.count(hit) && pitchMulti_.size() > 1 && !add)) pitchSelect(hit, add);   // pressing on a selected note keeps the selection so the group can be dragged
      else if (hit < 0 && !add) pitchSelect(-1, false);
      if (hit >= 0) pitchScrollTo_ = hit;
      pitchBandOn_ = hit < 0;                                                   // pressing on empty space starts a selection box
      if (pitchBandOn_) { pitchBand_[0] = (mouse.x - p0.x) / w * dur; pitchBand_[1] = lo + (p0.y + h - mouse.y) / h * (hi - lo); pitchBandAdd_ = add; }
    }
    if (ImGui::IsItemActive() && pitchSel_ >= 0 && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.f)) {
      const ImVec2 d = ImGui::GetIO().MouseDelta;
      const double semisPerPx = (hi - lo) / h;
      pitchDragSemis_ += -d.y * semisPerPx;
      const bool snap = ImGui::GetIO().KeyShift;
      if (snap) { const double whole = std::round(pitchDragSemis_); if (whole != 0) { pitchEditorDrag(static_cast<std::size_t>(pitchSel_), d.x / w * dur / rate, whole, true); pitchDragSemis_ -= whole; } else pitchEditorDrag(static_cast<std::size_t>(pitchSel_), d.x / w * dur / rate, 0, false); }
      else { pitchEditorDrag(static_cast<std::size_t>(pitchSel_), d.x / w * dur / rate, -d.y * semisPerPx, false); pitchDragSemis_ = 0; }
    }
    if (pitchBandOn_ && ImGui::IsItemActive()) {
      const double f1 = (mouse.x - p0.x) / w * dur, m1 = lo + (p0.y + h - mouse.y) / h * (hi - lo);
      dl->AddRectFilled(ImVec2(xOf(std::min(pitchBand_[0], f1)), yOf(std::max(pitchBand_[1], m1))), ImVec2(xOf(std::max(pitchBand_[0], f1)), yOf(std::min(pitchBand_[1], m1))), IM_COL32(255, 255, 255, 30));
      dl->AddRect(ImVec2(xOf(std::min(pitchBand_[0], f1)), yOf(std::max(pitchBand_[1], m1))), ImVec2(xOf(std::max(pitchBand_[0], f1)), yOf(std::min(pitchBand_[1], m1))), IM_COL32(255, 255, 255, 140));
    }
    if (pitchBandOn_ && ImGui::IsItemDeactivated()) {                          // released: select what the box touches
      const double f1 = (mouse.x - p0.x) / w * dur, m1 = lo + (p0.y + h - mouse.y) / h * (hi - lo);
      if (std::fabs(f1 - pitchBand_[0]) > dur * 0.004 || std::fabs(m1 - pitchBand_[1]) > 0.3) pitchSelectBox(pitchBand_[0], f1, pitchBand_[1], m1, pitchBandAdd_);
      pitchBandOn_ = false;
    }
    if (!ImGui::IsItemActive()) pitchDragSemis_ = 0;
    for (std::size_t i = 0; i < pitchNotes_.size(); ++i) {
      const auto& n = pitchNotes_[i];
      const bool sel = pitchMulti_.count(static_cast<int>(i)) != 0;
      const bool edited = std::fabs(n.shift) >= 0.005 || n.moveFrames != 0;
      if (edited) dl->AddRect(ImVec2(xOf(static_cast<double>(n.start)), yOf(n.midi) - 4), ImVec2(xOf(static_cast<double>(n.end)), yOf(n.midi) + 4), IM_COL32(150, 150, 160, 120));   // where it was
      const float x0 = xOf(static_cast<double>(n.start) + n.moveFrames), x1 = std::max(x0 + 3.f, xOf(static_cast<double>(n.end) + n.moveFrames)), y = yOf(n.targetMidi());
      if (hover.count(static_cast<int>(i))) dl->AddRect(ImVec2(x0 - 3.f, y - style::px(8.f)), ImVec2(x1 + 3.f, y + style::px(8.f)), IM_COL32(255, 255, 255, 230), 4.f, 0, 2.f);   // a saved selection under the mouse
      dl->AddRectFilled(ImVec2(x0, y - style::px(5.f)), ImVec2(x1, y + style::px(5.f)), sel ? IM_COL32(255, 190, 70, 255) : edited ? IM_COL32(110, 200, 150, 255) : IM_COL32(100, 160, 240, 255), 3.f);
    }
    if (hovered) ImGui::SetTooltip("Drag a note: up/down = pitch, left/right = time. Shift snaps pitch to semitones.");
    {  // the level of each note as a bar: drag a bar up or down (the line marks 0 dB; double-click a bar to reset it)
      const float lh = style::px(64.f);
      const ImVec2 q0 = ImGui::GetCursorScreenPos();
      ImGui::InvisibleButton("##pnlevel", ImVec2(w, lh));
      ImDrawList* d2 = ImGui::GetWindowDrawList();
      d2->AddRectFilled(q0, ImVec2(q0.x + w, q0.y + lh), IM_COL32(24, 26, 32, 255));
      auto yDb = [&](double db) { return q0.y + lh - static_cast<float>((db + 24.0) / 36.0) * lh; };
      d2->AddLine(ImVec2(q0.x, yDb(0)), ImVec2(q0.x + w, yDb(0)), IM_COL32(90, 94, 106, 255));
      const ImVec2 mp = ImGui::GetIO().MousePos;
      if (ImGui::IsItemActivated()) {
        pitchLevelSel_ = -1;
        for (std::size_t i = 0; i < pitchNotes_.size(); ++i) {
          const auto& n = pitchNotes_[i];
          if (mp.x >= xOf(static_cast<double>(n.start) + n.moveFrames) && mp.x <= xOf(static_cast<double>(n.end) + n.moveFrames)) pitchLevelSel_ = static_cast<int>(i);
        }
        if (pitchLevelSel_ >= 0) { if (!pitchMulti_.count(pitchLevelSel_)) pitchSelect(pitchLevelSel_, false); pitchSel_ = pitchLevelSel_; if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) pitchEditorSetLevel(static_cast<std::size_t>(pitchLevelSel_), 0.0); }
      }
      if (ImGui::IsItemActive() && pitchLevelSel_ >= 0 && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.f))
        pitchEditorSetLevel(static_cast<std::size_t>(pitchLevelSel_), (static_cast<double>(q0.y + lh - mp.y) / lh) * 36.0 - 24.0);
      if (!ImGui::IsItemActive()) pitchLevelSel_ = -1;
      for (std::size_t i = 0; i < pitchNotes_.size(); ++i) {
        const auto& n = pitchNotes_[i];
        const float x0 = xOf(static_cast<double>(n.start) + n.moveFrames), x1 = std::max(x0 + 3.f, xOf(static_cast<double>(n.end) + n.moveFrames));
        d2->AddRectFilled(ImVec2(x0, yDb(n.gainDb)), ImVec2(x1, q0.y + lh), pitchMulti_.count(static_cast<int>(i)) ? IM_COL32(255, 190, 70, 200) : IM_COL32(100, 160, 240, 170));
      }
    }
  }
  if (ImGui::BeginTable("##pn", 8, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0, 160))) {
    ImGui::TableSetupColumn("#", 0, 0.4f); ImGui::TableSetupColumn("At", 0, 0.8f); ImGui::TableSetupColumn("Note", 0, 1.f);
    ImGui::TableSetupColumn("Pitch (semitones)", 0, 2.f); ImGui::TableSetupColumn("Straighten", 0, 1.5f);
    ImGui::TableSetupColumn("Level (dB)", 0, 1.5f); ImGui::TableSetupColumn("Time (ms)", 0, 1.5f); ImGui::TableSetupColumn("Length", 0, 1.5f);
    ImGui::TableHeadersRow();
    for (std::size_t i = 0; i < pitchNotes_.size(); ++i) {
      auto& n = pitchNotes_[i];
      ImGui::PushID(static_cast<int>(i));
      ImGui::TableNextRow();
      if (pitchScrollTo_ == static_cast<int>(i)) { ImGui::SetScrollHereY(0.5f); pitchScrollTo_ = -1; }
      ImGui::TableNextColumn();
      { char lab[16]; std::snprintf(lab, sizeof lab, "%zu", i + 1);                 // click the number to select the note (Shift or Ctrl adds)
        if (ImGui::Selectable(lab, pitchMulti_.count(static_cast<int>(i)) != 0, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) pitchSelect(static_cast<int>(i), ImGui::GetIO().KeyShift || ImGui::GetIO().KeyCtrl); }
      ImGui::TableNextColumn(); ImGui::Text("%.2f s", static_cast<double>(n.start) / rate);
      ImGui::TableNextColumn();
      { const int m = static_cast<int>(std::lround(n.midi)); const int cents = static_cast<int>(std::lround((n.midi - m) * 100)); ImGui::Text("%s%d %+dc", names[((m % 12) + 12) % 12], m / 12 - 1, cents); }
      ImGui::TableNextColumn(); { float v = static_cast<float>(n.shift); ImGui::SetNextItemWidth(-1); if (ImGui::SliderFloat("##s", &v, -12.f, 12.f, "%+.2f")) n.shift = v; }
      ImGui::TableNextColumn(); { float v = static_cast<float>(n.straighten); ImGui::SetNextItemWidth(-1); if (ImGui::SliderFloat("##t", &v, 0.f, 1.f, "%.2f")) n.straighten = v; }
      ImGui::TableNextColumn(); { float v = static_cast<float>(n.gainDb); ImGui::SetNextItemWidth(-1); if (ImGui::SliderFloat("##g", &v, -24.f, 12.f, "%+.1f")) n.gainDb = v; }
      ImGui::TableNextColumn(); { float v = static_cast<float>(static_cast<double>(n.moveFrames) * 1000.0 / rate); ImGui::SetNextItemWidth(-1); if (ImGui::SliderFloat("##m", &v, -500.f, 500.f, "%+.0f")) n.moveFrames = static_cast<long long>(std::llround(v * rate / 1000.0)); }
      ImGui::TableNextColumn(); { float v = static_cast<float>(n.lengthRatio); ImGui::SetNextItemWidth(-1); if (ImGui::SliderFloat("##l", &v, 0.25f, 4.f, "x%.2f", ImGuiSliderFlags_Logarithmic)) n.lengthRatio = v; }
      ImGui::PopID();
    }
    ImGui::EndTable();
  }
}

}  // namespace wezt::ui
