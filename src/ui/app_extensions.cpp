// Extensions: session-wide tools that are not tied to a track. Built in: the Stem Separator and the Sound Library.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>

#include <imgui.h>

#include "io/wav.h"
#include "ui/app.h"

namespace wezt::ui {

namespace fs = std::filesystem;
using session::TrackId;

void App::registerExtension(Extension e) {
  for (auto& x : extensions_) if (x.id == e.id) { x = std::move(e); return; }
  extensions_.push_back(std::move(e));
}

void App::openExtension(const std::string& id, bool open) {
  if (open) openExtensions_.insert(id); else openExtensions_.erase(id);
}

void App::registerBuiltInExtensions() {
  registerExtension({"stems", "Stem Separator", "Splits a clip into Vocals, Drums, Bass and Other on this computer.", [](App& a) { a.drawStemSeparator(); }});
  registerExtension({"library", "Sound Library", "Audio files from folders you choose: search, audition, put on a track.", [](App& a) { a.drawSoundLibrary(); }});
}

void App::drawExtensions() {
  stemPoll();
  for (const auto& e : extensions_) {
    if (!extensionOpen(e.id)) continue;
    bool open = true;
    ImGui::SetNextWindowSize(ImVec2(440, 380), ImGuiCond_FirstUseEver);
    if (ImGui::Begin(e.name.c_str(), &open)) { ImGui::TextDisabled("%s", e.description.c_str()); ImGui::Separator(); if (e.draw) e.draw(*this); }
    ImGui::End();
    if (!open) openExtension(e.id, false);
  }
}

// ---------------------------------------------------------------------------------------------
// Stem Separator
bool App::stemSeparate(bool preferNeural) {
  if (stemState_ == StemState::Working) { setStatus("A split is already running"); return false; }
  session::Track* t = session_->track(selTrack_);
  const session::Clip* clip = nullptr;
  std::vector<session::Clip> list;
  if (t) { list = t->source->playlist(); for (const auto& c : list) if (c.id == selClip_ && c.audio) clip = &c; }
  if (!clip) { setStatus("Select an audio clip first, then split it into stems"); return false; }
  stemStopPreview();
  const std::int64_t avail = static_cast<std::int64_t>(clip->audio->frames);
  const std::int64_t from = std::clamp<std::int64_t>(clip->offset, 0, avail), to = std::clamp<std::int64_t>(clip->offset + clip->length, from, avail);
  if (to <= from) { setStatus("The clip is empty"); return false; }
  const unsigned chans = static_cast<unsigned>(std::min<std::size_t>(2, clip->audio->channels));
  AudioBuffer in(chans, static_cast<std::size_t>(to - from));
  for (unsigned ch = 0; ch < chans; ++ch) std::copy(clip->audio->channel(ch) + from, clip->audio->channel(ch) + to, in.channel(ch));
  stemStart_ = clip->start;
  stemName_ = clip->name.empty() ? t->name : clip->name;
  stemState_ = StemState::Working;
  stemMessage_ = "Splitting...";
  const double rate = session_->sampleRate();
  const std::string work = (fs::path(session_->recordFolder()) / "_stems").string();
  stemFuture_ = std::async(std::launch::async, [in = std::move(in), rate, preferNeural, work]() mutable {
    StemResult res;
    music::StemSet st;
    std::string err, method = "built-in DSP splitter";
    bool done = false;
    if (preferNeural && music::externalSeparatorAvailable()) {
      std::error_code ec;
      fs::create_directories(work, ec);
      const std::string tmp = (fs::path(work) / "in.wav").string();
      io::writeWavFloat(tmp, in, static_cast<unsigned>(rate));
      double r2 = 0;
      if (music::separateExternal(tmp, work, st, r2, &err)) { done = true; method = "Demucs (installed on this computer)"; }
    }
    if (!done && !music::separateDsp(in, rate, st, &err)) { res.message = "Could not split: " + err; return res; }
    res.ok = true;
    res.set = std::move(st);
    res.message = "Split with the " + method + (done ? "." : ". This method is rough: drums and bass separate usefully, vocals only when they are centred.");
    return res;
  });
  return true;
}

// The background split hands its result over here, on the UI thread.
void App::stemPoll() {
  if (!stemFuture_.valid() || stemFuture_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  StemResult r = stemFuture_.get();
  stemMessage_ = r.message;
  if (r.ok) { stemSet_ = std::move(r.set); stemState_ = StemState::Ready; }
  else stemState_ = StemState::Failed;
}

void App::stemWait() { if (stemFuture_.valid()) { stemFuture_.wait(); stemPoll(); } }

void App::stemStopPreview() {
  if (stemPreviewIdx_ < 0) return;
  engine_->transport().stop();
  if (session_->track(stemPreviewTrack_)) { bool was = deviceRunning_; if (was) device_->stop(); session_->removeTrack(stemPreviewTrack_); std::string e; if (was) device_->start(&e); }
  stemPreviewTrack_ = -1; stemPreviewIdx_ = -1;
}

// Plays one stem on its own: a throwaway track holds it and is soloed.
bool App::stemPreview(int index) {
  stemStopPreview();
  if (index < 0) return true;
  if (stemState_ != StemState::Ready || index > 3) return false;
  const AudioBuffer* b = index == 0 ? &stemSet_.vocals : index == 1 ? &stemSet_.drums : index == 2 ? &stemSet_.bass : &stemSet_.other;
  if (b->frames == 0) return false;
  std::string err;
  TrackId id = -1;
  const bool was = deviceRunning_;
  if (was) device_->stop();
  id = session_->addTrack("Stem preview", false, {0, 1});
  const int clip = id >= 0 ? session_->addBufferClip(id, "stem_preview", *b, 0, &err) : -1;
  if (was) { std::string e; device_->start(&e); }
  if (id < 0 || clip < 0) { if (id >= 0) session_->removeTrack(id); setStatus("Preview: " + err); return false; }
  session_->setSolo(id, true);
  stemPreviewTrack_ = id; stemPreviewIdx_ = index;
  engine_->transport().locate(0);
  engine_->transport().play();
  return true;
}

int App::stemAddTracks(unsigned mask) {
  if (stemState_ != StemState::Ready) return 0;
  stemStopPreview();
  static const char* names[4] = {"Vocals", "Drums", "Bass", "Other"};
  const AudioBuffer* bufs[4] = {&stemSet_.vocals, &stemSet_.drums, &stemSet_.bass, &stemSet_.other};
  int added = 0;
  const bool was = deviceRunning_;
  if (was) device_->stop();
  for (int i = 0; i < 4; ++i) {
    if (!(mask & (1u << i)) || bufs[i]->frames == 0) continue;
    const std::string nm = stemName_ + " - " + names[i];
    const TrackId id = session_->addTrack(nm, false, {0, 1});
    if (id < 0) continue;
    std::string err;
    if (session_->addBufferClip(id, nm, *bufs[i], stemStart_, &err) > 0) { ++added; selTrack_ = id; }
    else session_->removeTrack(id);
  }
  if (was) { std::string e; device_->start(&e); }
  setStatus("Added " + std::to_string(added) + (added == 1 ? " stem track" : " stem tracks"));
  return added;
}

void App::drawStemSeparator() {
  const bool working = stemState_ == StemState::Working;
  ImGui::BeginDisabled(working);
  if (ImGui::Button("Split selected clip")) stemSeparate(false);
  ImGui::EndDisabled();
  std::string which;
  if (music::externalSeparatorAvailable(&which)) {
    ImGui::SameLine();
    ImGui::BeginDisabled(working);
    if (ImGui::Button("Split with Demucs")) stemSeparate(true);
    ImGui::EndDisabled();
  }
  if (!stemMessage_.empty()) ImGui::TextWrapped("%s", stemMessage_.c_str());
  if (working) ImGui::TextDisabled("Working on this computer...");
  if (stemState_ == StemState::Ready) {
    static unsigned mask = 0xF;
    static const char* names[4] = {"Vocals", "Drums", "Bass", "Other"};
    for (int i = 0; i < 4; ++i) {
      ImGui::PushID(i);
      bool on = (mask >> i) & 1u;
      if (ImGui::Checkbox(names[i], &on)) mask = on ? (mask | (1u << i)) : (mask & ~(1u << i));
      ImGui::SameLine(110);
      if (ImGui::Button(stemPreviewing() == i ? "Stop" : "Preview")) stemPreview(stemPreviewing() == i ? -1 : i);
      ImGui::PopID();
    }
    if (ImGui::Button("Add checked stems as tracks")) stemAddTracks(mask);
  } else if (stemState_ == StemState::Idle) {
    ImGui::TextDisabled("Select a clip on the timeline, then split it.");
  }
}

// ---------------------------------------------------------------------------------------------
// Sound Library
void App::libraryAddFolder(const std::string& dir) {
  if (dir.empty() || std::find(libraryDirs_.begin(), libraryDirs_.end(), dir) != libraryDirs_.end()) return;
  libraryDirs_.push_back(dir);
  libraryScan();
}

void App::libraryScan() {
  libraryFiles_.clear();
  for (const auto& d : libraryDirs_) {
    std::error_code ec;
    for (fs::recursive_directory_iterator it(d, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
      if (it.depth() > 5) { it.disable_recursion_pending(); continue; }
      std::error_code e2;
      if (!it->is_regular_file(e2)) continue;
      std::string ext = it->path().extension().string();
      std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (ext == ".wav") libraryFiles_.push_back(it->path().string());
    }
  }
  std::sort(libraryFiles_.begin(), libraryFiles_.end());
}

bool App::libraryInsert(const std::string& path) {
  session::Track* t = session_->track(selTrack_);
  if (!t) { setStatus("Select a track first"); return false; }
  std::string err;
  const bool was = deviceRunning_;
  if (was) device_->stop();
  const int id = session_->addFileClip(selTrack_, path, position(), &err);
  if (was) { std::string e; device_->start(&e); }
  if (id < 0) { setStatus("Could not load " + path + ": " + err); return false; }
  selClip_ = id;
  setStatus("Placed \""+ fs::path(path).stem().string() + "\" at the playhead");
  return true;
}

void App::drawSoundLibrary() {
  char buf[512];
  std::snprintf(buf, sizeof buf, "%s", libraryPreviewTrackName_.c_str());
  ImGui::SetNextItemWidth(-90);
  if (ImGui::InputTextWithHint("##libdir", "folder with .wav files", buf, sizeof buf, ImGuiInputTextFlags_EnterReturnsTrue)) { libraryAddFolder(buf); libraryPreviewTrackName_.clear(); }
  else libraryPreviewTrackName_ = buf;
  ImGui::SameLine();
  if (ImGui::Button("Add folder")) { libraryAddFolder(libraryPreviewTrackName_); libraryPreviewTrackName_.clear(); }
  char f[128];
  std::snprintf(f, sizeof f, "%s", libraryFilter_.c_str());
  ImGui::SetNextItemWidth(-1);
  if (ImGui::InputTextWithHint("##libfilter", "search", f, sizeof f)) libraryFilter_ = f;
  ImGui::TextDisabled("%zu folders, %zu files. Double-click a file to put it on the selected track at the playhead.", libraryDirs_.size(), libraryFiles_.size());
  if (ImGui::BeginChild("##liblist", ImVec2(0, 0), true)) {
    std::string needle = libraryFilter_;
    std::transform(needle.begin(), needle.end(), needle.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    int shown = 0;
    for (const auto& p : libraryFiles_) {
      const std::string name = fs::path(p).stem().string();
      std::string low = name;
      std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      if (!needle.empty() && low.find(needle) == std::string::npos) continue;
      if (++shown > 400) break;
      if (ImGui::Selectable((name + "##" + p).c_str(), false, ImGuiSelectableFlags_AllowDoubleClick) && ImGui::IsMouseDoubleClicked(0)) libraryInsert(p);
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", p.c_str());
    }
  }
  ImGui::EndChild();
}

}  // namespace wezt::ui
