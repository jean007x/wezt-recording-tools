// Interchange: OpenTimelineIO and CMX3600 EDL import and export (see io/interchange.h for what travels).
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include "io/interchange.h"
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

io::EditTrack App::editTrackOf(TrackId id) const {
  io::EditTrack et;
  session::Track* t = session_->track(id);
  if (!t) return et;
  et.name = t->name;
  for (const auto& c : t->source->playlist()) {
    io::EditClip e;
    e.name = c.name.empty() ? fs::path(c.file).stem().string() : c.name;
    e.file = c.file; e.start = c.start; e.offset = c.offset; e.length = c.length;
    e.gainDb = c.gainDb; e.fadeIn = c.fadeIn; e.fadeOut = c.fadeOut;
    e.mediaLength = c.audio ? static_cast<std::int64_t>(c.audio->frames) : 0;
    et.clips.push_back(std::move(e));
  }
  return et;
}

bool App::exportOtio(const std::string& path) {
  io::EditTimeline tl;
  tl.rate = session_->sampleRate();
  tl.name = sessionName_.empty() ? "Wezt session" : fs::path(sessionName_).stem().string();
  for (TrackId id : session_->trackIds()) tl.tracks.push_back(editTrackOf(id));
  if (!writeText(path, io::toOtio(tl))) { setStatus("Could not write " + path); return false; }
  setStatus("Exported " + std::to_string(tl.tracks.size()) + " tracks to " + path);
  return true;
}

bool App::exportEdl(const std::string& path, TrackId track, int fps) {
  if (!session_->track(track)) { setStatus("Select a track to export"); return false; }
  io::EdlOptions o; o.fps = fps;
  if (!writeText(path, io::toEdl(editTrackOf(track), session_->sampleRate(), o))) { setStatus("Could not write " + path); return false; }
  setStatus("Exported track \"" + session_->track(track)->name + "\" to " + path);
  return true;
}

std::string App::interchangeResolve(const std::string& file, const std::string& name) const {
  std::error_code ec;
  if (!file.empty() && fs::is_regular_file(file, ec)) return file;
  std::string base = file.empty() ? name : fs::path(file).filename().string();
  if (base.empty()) return {};
  if (fs::path(base).extension().empty()) base += ".wav";
  std::vector<std::string> dirs{session_->recordFolder()};
  for (const auto& d : libraryDirs_) dirs.push_back(d);
  for (const auto& kv : connectors_.folders) dirs.push_back(kv.second);
  for (const auto& d : dirs) {
    if (d.empty() || !fs::is_directory(d, ec)) continue;
    const fs::path direct = fs::path(d) / base;
    if (fs::is_regular_file(direct, ec)) return direct.string();
    int seen = 0;
    for (fs::recursive_directory_iterator it(d, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end && seen < 20000; it.increment(ec), ++seen)
      if (it->is_regular_file(ec) && it->path().filename() == base) return it->path().string();
  }
  return {};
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
  int tracks = 0;
  for (const auto& et : tl.tracks) {
    const TrackId id = session_->addTrack(et.name.empty() ? "Track" : et.name, false, {0, 1});
    if (id < 0) continue;
    ++tracks; made.push_back(id);
    for (const auto& ec : et.clips) {
      const std::string resolved = interchangeResolve(ec.file, ec.name);
      int cid = -1;
      std::string err;
      if (!resolved.empty()) cid = session_->addFileClip(id, resolved, ec.start, &err);
      session::Track* t = session_->track(id);
      if (cid >= 0 && t) {
        auto list = t->source->playlist();
        for (auto& c : list) if (c.id == cid) {
          const std::int64_t media = c.length;                  // addFileClip made the clip the whole file
          c.offset = std::clamp<std::int64_t>(ec.offset, 0, std::max<std::int64_t>(0, media - 1));
          c.length = std::clamp<std::int64_t>(ec.length, 1, std::max<std::int64_t>(1, media - c.offset));
          c.start = std::max<std::int64_t>(0, ec.start);
          if (!ec.name.empty()) c.name = ec.name;
          c.gainDb = static_cast<float>(ec.gainDb); c.fadeIn = std::min(ec.fadeIn, c.length / 2); c.fadeOut = std::min(ec.fadeOut, c.length / 2);
        }
        t->source->setPlaylist(std::move(list));
      } else {                                                  // file not found (or not a WAV): an offline clip keeps the place and the name
        session::Clip c;
        c.file = ec.file; c.name = ec.name; c.start = std::max<std::int64_t>(0, ec.start); c.offset = std::max<std::int64_t>(0, ec.offset); c.length = std::max<std::int64_t>(1, ec.length);
        c.muted = false; c.gainDb = static_cast<float>(ec.gainDb); c.fadeIn = std::min(ec.fadeIn, c.length / 2); c.fadeOut = std::min(ec.fadeOut, c.length / 2);
        session_->addClip(id, std::move(c));
        ++offline;
      }
      ++clips;
    }
  }
  (void)tracks;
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
