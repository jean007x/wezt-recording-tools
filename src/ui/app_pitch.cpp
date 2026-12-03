// Pitch Editor: note-level pitch editing of one monophonic clip (see music/note_edit.h).
#include <algorithm>
#include <cmath>

#include <imgui.h>

#include "ui/app.h"

#define WEZT_PAUSED(body) do { const bool _was = deviceRunning_; if (_was) device_->stop(); body; std::string _e; if (_was) device_->start(&_e); } while (0)

namespace wezt::ui {

int App::pitchEditorAnalyze() {
  pitchNotes_.clear();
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
    setStatus(pitchNotes_.empty() ? "No notes found: this works on one clear voice or instrument at a time" : "Found " + std::to_string(pitchNotes_.size()) + " notes");
    return static_cast<int>(pitchNotes_.size());
  }
  setStatus("Select an audio clip first");
  return 0;
}

void App::pitchEditorSnap(int root, bool minor, bool chromatic, double strength) {
  if (chromatic) music::snapPitchNotesChromatic(pitchNotes_, strength);
  else music::snapPitchNotes(pitchNotes_, music::Key{root, minor ? music::Mode::Minor : music::Mode::Major}, strength);
}

void App::pitchEditorReset() { for (auto& n : pitchNotes_) { n.shift = 0; n.straighten = 0; n.gainDb = 0; n.moveFrames = 0; n.lengthRatio = 1.0; } }

bool App::pitchEditorApply() {
  if (pitchNotes_.empty() || pitchClipId_ < 0) { setStatus("Analyze a clip first"); return false; }
  bool any = false;
  for (const auto& n : pitchNotes_) if (std::fabs(n.shift) >= 0.005 || n.straighten > 0 || std::fabs(n.gainDb) >= 0.005 || n.moveFrames != 0 || std::fabs(n.lengthRatio - 1.0) > 1e-3) any = true;
  if (!any) { setStatus("No note has been changed"); return false; }
  const auto notes = pitchNotes_;
  std::string err;
  bool ok = false;
  WEZT_PAUSED(ok = session_->processClip(pitchClipTrack_, pitchClipId_, "pitch", [&](AudioBuffer& b, double rate, std::string*) { b = music::applyPitchNotes(b, rate, notes); return true; }, &err));
  if (!ok) { setStatus("Pitch edit: " + err); return false; }
  setStatus("Pitch edit applied; the original file is untouched");
  pitchNotes_.clear();
  return true;
}

void App::drawPitchEditor() {
  ImGui::TextWrapped("Edits single notes of a monophonic clip (one voice or instrument at a time): pitch, drift and vibrato, level, position in time and length. Select a clip, press Analyze, edit, then Apply. A new file is written; the original stays.");
  if (ImGui::Button("Analyze selected clip")) pitchEditorAnalyze();
  static int root = 0; static bool minor = false; static float strength = 1.f;
  static const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  ImGui::SetNextItemWidth(60);
  if (ImGui::BeginCombo("Key", names[root])) { for (int i = 0; i < 12; ++i) if (ImGui::Selectable(names[i], i == root)) root = i; ImGui::EndCombo(); }
  ImGui::SameLine(); ImGui::Checkbox("minor", &minor);
  ImGui::SameLine(); ImGui::SetNextItemWidth(100); ImGui::SliderFloat("strength", &strength, 0.f, 1.f, "%.2f");
  ImGui::BeginDisabled(pitchNotes_.empty());
  if (ImGui::Button("Snap to key")) pitchEditorSnap(root, minor, false, strength);
  ImGui::SameLine(); if (ImGui::Button("Snap to semitones")) pitchEditorSnap(0, false, true, strength);
  ImGui::SameLine(); if (ImGui::Button("Reset")) pitchEditorReset();
  ImGui::SameLine(); if (ImGui::Button("Apply")) pitchEditorApply();
  ImGui::EndDisabled();
  if (pitchNotes_.empty()) { ImGui::TextDisabled("No notes yet."); return; }
  const double rate = session_->sampleRate();
  if (ImGui::BeginTable("##pn", 8, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp, ImVec2(0, 0))) {
    ImGui::TableSetupColumn("#", 0, 0.4f); ImGui::TableSetupColumn("At", 0, 0.8f); ImGui::TableSetupColumn("Note", 0, 1.f);
    ImGui::TableSetupColumn("Pitch (semitones)", 0, 2.f); ImGui::TableSetupColumn("Straighten", 0, 1.5f);
    ImGui::TableSetupColumn("Level (dB)", 0, 1.5f); ImGui::TableSetupColumn("Time (ms)", 0, 1.5f); ImGui::TableSetupColumn("Length", 0, 1.5f);
    ImGui::TableHeadersRow();
    for (std::size_t i = 0; i < pitchNotes_.size(); ++i) {
      auto& n = pitchNotes_[i];
      ImGui::PushID(static_cast<int>(i));
      ImGui::TableNextRow();
      ImGui::TableNextColumn(); ImGui::Text("%zu", i + 1);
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
