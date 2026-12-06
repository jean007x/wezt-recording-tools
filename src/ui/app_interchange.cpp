// Interchange: OpenTimelineIO and CMX3600 EDL import and export (see io/interchange.h for what travels).
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include "io/interchange.h"
#include "session/timeline_io.h"
#include "ui/app.h"
#include "ui/style.h"

namespace wezt::ui {

namespace fs = std::filesystem;
using session::TrackId;

namespace {
bool readText(const std::string& path, std::string& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::ostringstream ss; ss << f.rdbuf(); out = ss.str();
  return true;
}
bool writeText(const std::string& path, const std::string& text) {
  std::ofstream f(path, std::ios::binary | std::ios::trunc);
  if (!f) return false;
  f << text;
  return static_cast<bool>(f);
}
}  // namespace

bool App::exportOtio(const std::string& path) {
  io::EditTimeline tl;
  tl.rate = session_->sampleRate();
  tl.name = sessionName_.empty() ? "Wezt session" : fs::path(sessionName_).stem().string();
  for (TrackId id : session_->trackIds()) tl.tracks.push_back(session::editTrackOf(*session_, id));
  if (!writeText(path, io::toOtio(tl))) { setStatus("Could not write " + path); return false; }
  setStatus("Exported " + std::to_string(tl.tracks.size()) + " tracks to " + path);
  return true;
}

bool App::exportEdl(const std::string& path, TrackId track, int fps) {
  if (!session_->track(track)) { setStatus("Select a track to export"); return false; }
  io::EdlOptions o; o.fps = fps;
  if (!writeText(path, io::toEdl(session::editTrackOf(*session_, track), session_->sampleRate(), o))) { setStatus("Could not write " + path); return false; }
  setStatus("Exported track \"" + session_->track(track)->name + "\" to " + path);
  return true;
}

bool App::interchangePlace(const io::EditTimeline& tl) {
  auto made = std::make_shared<std::vector<TrackId>>();
  int clips = 0, offline = 0;
  placeTimeline(tl, *made, clips, offline);
  interchangeReport_ = std::to_string(clips) + " clips on " + std::to_string(made->size()) + " tracks" + (offline ? ", " + std::to_string(offline) + " offline (media not found)" : std::string());
  setStatus("Imported " + interchangeReport_);
  if (made->empty()) return false;
  edit::UndoStep st;                                   // one step backs the whole import out (and puts it back)
  st.label = "Import timeline";
  st.undo = [this, made] {
    const bool was = deviceRunning_;
    if (was) device_->stop();
    for (TrackId id : *made) session_->removeTrack(id);
    made->clear();
    if (was) { std::string e; device_->start(&e); }
  };
  st.redo = [this, made, tl] { int c = 0, o = 0; made->clear(); placeTimeline(tl, *made, c, o); };
  undo_.record(std::move(st));
  return true;
}

void App::placeTimeline(const io::EditTimeline& tl, std::vector<TrackId>& made, int& clips, int& offline) {
  const bool was = deviceRunning_;
  if (was) device_->stop();
  std::vector<std::string> dirs(libraryDirs_.begin(), libraryDirs_.end());
  for (const auto& kv : connectors_.folders) dirs.push_back(kv.second);
  const auto r = session::placeTimeline(*session_, tl, dirs);
  made = r.made; clips = r.clips; offline = r.offline;
  if (was) { std::string e; device_->start(&e); }
}

bool App::importOtio(const std::string& path) {
  std::string text, err;
  interchangeWarnings_.clear();
  if (!readText(path, text)) { setStatus("Could not read " + path); return false; }
  io::EditTimeline tl; tl.rate = session_->sampleRate();
  if (!io::fromOtio(text, tl, &interchangeWarnings_, &err)) { setStatus(err); interchangeReport_ = err; return false; }
  return interchangePlace(tl);
}

bool App::importEdl(const std::string& path, int fps) {
  std::string text, err;
  interchangeWarnings_.clear();
  if (!readText(path, text)) { setStatus("Could not read " + path); return false; }
  io::EdlOptions o; o.fps = fps;
  io::EditTrack et;
  if (!io::fromEdl(text, session_->sampleRate(), o, et, &interchangeWarnings_, &err)) { setStatus(err); interchangeReport_ = err; return false; }
  io::EditTimeline tl; tl.rate = session_->sampleRate();
  tl.tracks.push_back(std::move(et));
  return interchangePlace(tl);
}

void App::drawInterchange() {
  ImGui::TextWrapped("Exchange the arrangement with other editors: OpenTimelineIO (.otio) keeps every track at sample accuracy; an EDL (CMX3600) holds one track, rounded to frames. Positions, source ranges, file names and clip names travel; OTIO also keeps clip gain and fades (other programs ignore those). Effects do not travel.");
  ImGui::InputText("File", &interchangePath_);
  static const int rates[] = {24, 25, 30};
  int ri = interchangeFps_ == 24 ? 0 : interchangeFps_ == 30 ? 2 : 1;
  ImGui::SetNextItemWidth(style::px(100.f));
  if (ImGui::Combo("EDL frame rate", &ri, "24\0" "25\0" "30\0")) interchangeFps_ = rates[ri];
  ImGui::BeginDisabled(interchangePath_.empty());
  if (ImGui::Button("Export OTIO")) exportOtio(interchangePath_);
  ImGui::SameLine();
  if (ImGui::Button("Export selected track as EDL")) exportEdl(interchangePath_, selTrack_, interchangeFps_);
  if (ImGui::Button("Import OTIO")) importOtio(interchangePath_);
  ImGui::SameLine();
  if (ImGui::Button("Import EDL (new track)")) importEdl(interchangePath_, interchangeFps_);
  ImGui::EndDisabled();
  if (!interchangeReport_.empty()) ImGui::TextWrapped("%s", interchangeReport_.c_str());
  for (const auto& w : interchangeWarnings_) ImGui::TextDisabled("- %s", w.c_str());
}

}  // namespace wezt::ui
