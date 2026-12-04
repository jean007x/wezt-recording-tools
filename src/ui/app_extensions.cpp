// Extensions: session-wide tools that are not tied to a track. Built in: the Stem Separator and the Sound Library.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include "io/audio_file.h"
#include "io/http_fetch.h"
#include "io/wav.h"
#include "ui/app.h"
#include "ui/style.h"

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
  registerExtension({"stems", "Stem Separator", "Splits a clip into up to six stems (Vocals, Drums, Bass, Guitar, Keys, Other), or four, on this computer.", [](App& a) { a.drawStemSeparator(); }});
  registerExtension({"headfit", "Wezt HeadFit", "Headphone monitoring fitted to your head: width, far-ear shadow, ear-notch height cue, headphone tilt.", [](App& a) { a.drawHeadFit(); }});
  registerExtension({"partners", "Partner Libraries", "Splice, Soundly, Pro Sound Effects and your own folders; online search of Freesound and Openverse.", [](App& a) { a.drawPartners(); }});
  registerExtension({"folders", "Routing Folders", "Fold tracks into a folder with its own fader and mute; the tracks are routed through it.", [](App& a) { a.drawRoutingFolders(); }});
  registerExtension({"workspace", "Workspace", "Find audio files in your sound folders, partner folders and this project: length, rate, channels, search, preview, place.", [](App& a) { a.drawWorkspace(); }});
  registerExtension({"pitch", "Pitch Editor", "Move single notes of a monophonic clip, snap them to a key, or straighten vibrato (formants kept).", [](App& a) { a.drawPitchEditor(); }});
  registerExtension({"interchange", "Interchange", "OpenTimelineIO and EDL (CMX3600) import and export of the arrangement.", [](App& a) { a.drawInterchange(); }});
  registerExtension({"library", "Sound Library", "Audio files from folders you choose: search, audition, put on a track.", [](App& a) { a.drawSoundLibrary(); }});
}

void App::drawExtensions() {
  stemPoll();
  onlinePoll();
  for (const auto& e : extensions_) {
    if (!extensionOpen(e.id)) continue;
    bool open = true;
    ImGui::SetNextWindowSize(ImVec2(style::px(440.f), style::px(380.f)), ImGuiCond_FirstUseEver);
    if (ImGui::Begin(e.name.c_str(), &open)) { ImGui::TextDisabled("%s", e.description.c_str()); ImGui::Separator(); if (e.draw) e.draw(*this); }
    ImGui::End();
    if (!open) openExtension(e.id, false);
  }
}

// ---------------------------------------------------------------------------------------------
// Stem Separator
bool App::stemSeparate(bool preferNeural, int stems, bool hq) {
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
  stemFuture_ = std::async(std::launch::async, [in = std::move(in), rate, preferNeural, work, stems, hq]() mutable {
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
      const std::string model = stems == 6 ? "htdemucs_6s" : hq ? "htdemucs_ft" : "";
      if (music::separateExternal(tmp, work, st, r2, &err, model)) { done = true; method = "Demucs (installed on this computer)"; }
    }
    music::SeparationOptions so; so.stems = stems == 6 ? 6 : 4; so.highQuality = hq;
    if (!done && !music::separateDsp(in, rate, st, &err, so)) { res.message = "Could not split: " + err; return res; }
    res.ok = true;
    res.set = std::move(st);
    res.message = "Split with the " + method + (done ? "." : ". This method is rough: drums and bass separate usefully, vocals only when they are centred" + std::string(stems == 6 ? ", and guitar and keys are told apart only by how steady they are." : "."));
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
  if (stemState_ != StemState::Ready || index > 5) return false;
  const AudioBuffer* b = index == 0 ? &stemSet_.vocals : index == 1 ? &stemSet_.drums : index == 2 ? &stemSet_.bass : index == 3 ? &stemSet_.other : index == 4 ? &stemSet_.guitar : &stemSet_.keys;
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
  static const char* names[6] = {"Vocals", "Drums", "Bass", "Other", "Guitar", "Keys"};
  const AudioBuffer* bufs[6] = {&stemSet_.vocals, &stemSet_.drums, &stemSet_.bass, &stemSet_.other, &stemSet_.guitar, &stemSet_.keys};
  int added = 0;
  const bool was = deviceRunning_;
  if (was) device_->stop();
  for (int i = 0; i < 6; ++i) {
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
  static int mode = 0;   // 0 six stems, 1 four stems, 2 four stems (high quality)
  ImGui::SetNextItemWidth(style::px(220.f));
  ImGui::Combo("Stems", &mode, "Six: Vocals Drums Bass Guitar Keys Other\0Four: Vocals Drums Bass Other\0Four, high quality (slower)\0");
  const int nStems = mode == 0 ? 6 : 4;
  ImGui::BeginDisabled(working);
  if (ImGui::Button("Split selected clip")) stemSeparate(false, nStems, mode == 2);
  ImGui::EndDisabled();
  std::string which;
  if (music::externalSeparatorAvailable(&which)) {
    ImGui::SameLine();
    ImGui::BeginDisabled(working);
    if (ImGui::Button("Split with Demucs")) stemSeparate(true, nStems, mode == 2);
    ImGui::EndDisabled();
  }
  if (!stemMessage_.empty()) ImGui::TextWrapped("%s", stemMessage_.c_str());
  if (working) ImGui::TextDisabled("Working on this computer...");
  if (stemState_ == StemState::Ready) {
    static unsigned mask = 0x3F;
    static const char* names[6] = {"Vocals", "Drums", "Bass", "Other", "Guitar", "Keys"};
    for (int i = 0; i < 6; ++i) {
      if (i >= 4 && stemSet_.guitar.frames == 0) break;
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
      if (ext == ".wav" || ext == ".mp3") libraryFiles_.push_back(it->path().string());
    }
  }
  std::sort(libraryFiles_.begin(), libraryFiles_.end());
}

bool App::libraryInsert(const std::string& path) {
  session::Track* t = session_->track(selTrack_);
  if (!t) { setStatus("Select a track first"); return false; }
  std::string err;
  std::string ext = fs::path(path).extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  const bool was = deviceRunning_;
  if (was) device_->stop();
  int id = -1;
  if (ext == ".mp3") {   // decoded and written into the project's audio folder as a WAV
    io::StereoClip sc;
    if (io::loadStereoClip(path, sc, &err, 300.0)) {
      sc = io::resampled(sc, static_cast<unsigned>(session_->sampleRate()));
      AudioBuffer b(2, sc.frames());
      std::copy(sc.l.begin(), sc.l.end(), b.channel(0)); std::copy(sc.r.begin(), sc.r.end(), b.channel(1));
      id = session_->addBufferClip(selTrack_, fs::path(path).stem().string(), b, position(), &err);
    }
  } else id = session_->addFileClip(selTrack_, path, position(), &err);
  if (was) { std::string e; device_->start(&e); }
  if (id < 0) { setStatus("Could not load " + path + ": " + err); return false; }
  selClip_ = id;
  setStatus("Placed \""+ fs::path(path).stem().string() + "\" at the playhead");
  return true;
}

void App::drawSoundLibrary() {
  char buf[512];
  std::snprintf(buf, sizeof buf, "%s", libraryPreviewTrackName_.c_str());
  ImGui::SetNextItemWidth(-style::px(90.f));
  if (ImGui::InputTextWithHint("##libdir", "folder with .wav or .mp3 files", buf, sizeof buf, ImGuiInputTextFlags_EnterReturnsTrue)) { libraryAddFolder(buf); libraryPreviewTrackName_.clear(); }
  else libraryPreviewTrackName_ = buf;
  ImGui::SameLine();
  if (ImGui::Button("Add folder")) { libraryAddFolder(libraryPreviewTrackName_); libraryPreviewTrackName_.clear(); }
  char f[128];
  std::snprintf(f, sizeof f, "%s", libraryFilter_.c_str());
  ImGui::SetNextItemWidth(-style::px(1.f));
  if (ImGui::InputTextWithHint("##libfilter", "search", f, sizeof f)) libraryFilter_ = f;
  ImGui::TextDisabled("%zu folders, %zu files. Double-click a file to put it on the selected track at the playhead.", libraryDirs_.size(), libraryFiles_.size());
  if (ImGui::BeginChild("##liblist", ImVec2(style::px(0.f), style::px(0.f)), true)) {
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


// ---------------------------------------------------------------------------------------------
// Wezt HeadFit
void App::attachHeadphoneStage() {
  immersive::HeadphoneMonitor* m = &headMonitor_;
  engine_->setMonitorStage([m](float* l, float* r, std::size_t n) { m->process(l, r, n); }, [m](double rate) { m->prepare(rate, 4096); });
  headMonitor_.prepare(session_->sampleRate(), 4096);
  engine_->setMonitorStageOn(headphoneOn_);
}

void App::setHeadphoneMonitor(bool on) {
  headphoneOn_ = on;
  engine_->setMonitorStageOn(on);
  setStatus(on ? "Headphone monitor on (" + headMonitor_.profile().name + ")" : "Headphone monitor off");
}

void App::setHeadProfile(const immersive::HeadProfile& p) {
  const bool was = deviceRunning_;
  if (was) device_->stop();
  headMonitor_.setProfile(p);
  headMonitor_.prepare(session_->sampleRate(), 4096);
  if (was) { std::string e; device_->start(&e); }
  saveHeadProfile();
}

bool App::saveHeadProfile(const std::string& path) const {
  const std::string to = path.empty() ? immersive::headProfilePath() : path;
  return !to.empty() && immersive::saveProfile(to, headMonitor_.profile());
}

bool App::loadHeadProfile(const std::string& path) {
  const std::string from = path.empty() ? immersive::headProfilePath() : path;
  immersive::HeadProfile p;
  if (from.empty() || !immersive::loadProfile(from, p)) return false;
  const bool was = deviceRunning_;
  if (was) device_->stop();
  headMonitor_.setProfile(p);
  headMonitor_.prepare(session_->sampleRate(), 4096);
  if (was) { std::string e; device_->start(&e); }
  return true;
}

// Four clicks a second, hard left: with the monitor on, the delay of the click in the right ear is what the head width sets.
bool App::headFitTestClicks(bool on) {
  stemStopPreview();
  if (!on) return true;
  const double rate = session_->sampleRate();
  AudioBuffer b(2, static_cast<std::size_t>(rate * 8));
  for (std::size_t at = 0; at + 200 < b.frames; at += static_cast<std::size_t>(rate / 4))
    for (std::size_t i = 0; i < 120; ++i) b.channel(0)[at + i] = 0.5f * std::exp(-static_cast<float>(i) / 25.f) * (i % 2 ? -1.f : 1.f);
  std::string err;
  const bool was = deviceRunning_;
  if (was) device_->stop();
  const TrackId id = session_->addTrack("HeadFit test", false, {0, 1});
  const int clip = id >= 0 ? session_->addBufferClip(id, "headfit_test", b, 0, &err) : -1;
  if (was) { std::string e; device_->start(&e); }
  if (id < 0 || clip < 0) { if (id >= 0) session_->removeTrack(id); setStatus("Test clicks: " + err); return false; }
  session_->setSolo(id, true);
  stemPreviewTrack_ = id; stemPreviewIdx_ = 99;
  engine_->transport().locate(0);
  engine_->transport().play();
  return true;
}

void App::drawHeadFit() {
  immersive::HeadProfile p = headMonitor_.profile();
  bool on = headphoneOn_;
  if (ImGui::Checkbox("Headphone monitor (use headphones)", &on)) setHeadphoneMonitor(on);
  ImGui::TextDisabled("Monitoring only: bounces and exports are not affected. A model of a head, not a measured one.");
  bool changed = false;
  float w = static_cast<float>(p.headWidthMm), sh = static_cast<float>(p.shadowDb), nt = static_cast<float>(p.pinnaNotchHz), tl = static_cast<float>(p.tiltDb);
  changed |= ImGui::SliderFloat("Head width (mm)", &w, 140.f, 210.f, "%.0f");
  changed |= ImGui::SliderFloat("Far-ear shadow (dB)", &sh, 0.f, 14.f, "%.1f");
  changed |= ImGui::SliderFloat("Ear notch (Hz)", &nt, 5000.f, 11000.f, "%.0f");
  changed |= ImGui::SliderFloat("Headphone tilt (dB)", &tl, -6.f, 6.f, "%.1f");
  if (changed) { p.headWidthMm = w; p.shadowDb = sh; p.pinnaNotchHz = nt; p.tiltDb = tl; setHeadProfile(p); }
  ImGui::Separator();
  ImGui::TextDisabled("Fit by measuring: head circumference around the brow (mm)");
  ImGui::SetNextItemWidth(style::px(80.f));
  ImGui::InputText("##circ", headFitCirc_, sizeof headFitCirc_, ImGuiInputTextFlags_CharsDecimal);
  ImGui::SameLine();
  if (ImGui::Button("Use circumference")) setHeadProfile(immersive::profileFromCircumference(std::atof(headFitCirc_), p));
  ImGui::TextDisabled("Fit by ear: play the clicks and set the delay at which they seem to sit right at your left ear");
  float ms = static_cast<float>(headFitMatchMs_);
  if (ImGui::SliderFloat("Matched delay (ms)", &ms, 0.3f, 0.9f, "%.2f")) headFitMatchMs_ = ms;
  if (ImGui::Button(stemPreviewing() == 99 ? "Stop clicks" : "Play test clicks")) headFitTestClicks(stemPreviewing() != 99);
  ImGui::SameLine();
  if (ImGui::Button("Fit from delay")) setHeadProfile(immersive::profileFromItd(headFitMatchMs_, p));
  ImGui::Text("This head: %.0f mm wide, widest delay %.2f ms", p.headWidthMm, immersive::maxItdMs(p));
  ImGui::Separator();
  ImGui::SetNextItemWidth(style::px(160.f));
  ImGui::InputText("Name", headFitName_, sizeof headFitName_);
  ImGui::SameLine();
  if (ImGui::Button("Save profile")) { if (headFitName_[0]) { p.name = headFitName_; setHeadProfile(p); } setStatus(saveHeadProfile() ? "Head profile saved" : "Could not save the head profile"); }
  ImGui::SameLine();
  if (ImGui::Button("Reset")) setHeadProfile(immersive::HeadProfile{});
}


// ---------------------------------------------------------------------------------------------
// Partner libraries
bool App::connectorSetFolder(const std::string& name, const std::string& folder) {
  std::error_code ec;
  if (name.empty() || name.find_first_of("=\r\n") != std::string::npos || !fs::is_directory(folder, ec)) { setStatus("That folder does not exist"); return false; }
  connectors_.folders[name] = folder;
  const std::string sp = library::settingsPath();
  if (!sp.empty()) library::saveSettings(sp, connectors_);
  libraryAddFolder(folder);
  return true;
}

std::string App::connectorFolder(const std::string& name) const {
  auto it = connectors_.folders.find(name);
  return it == connectors_.folders.end() ? std::string() : it->second;
}

void App::connectorSetFreesoundKey(const std::string& key) {
  connectors_.freesoundKey.clear();
  for (char c : key) { if (!std::isalnum(static_cast<unsigned char>(c))) break; connectors_.freesoundKey += c; }
  const std::string sp = library::settingsPath();
  if (!sp.empty()) library::saveSettings(sp, connectors_);
}

void App::connectorLoad() {
  const std::string sp = library::settingsPath();
  if (!sp.empty()) library::loadSettings(sp, connectors_);
  for (const auto& kv : connectors_.folders) {
    std::error_code ec;
    if (fs::is_directory(kv.second, ec) && std::find(libraryDirs_.begin(), libraryDirs_.end(), kv.second) == libraryDirs_.end()) libraryDirs_.push_back(kv.second);
  }
  if (!libraryDirs_.empty()) libraryScan();
}

bool App::onlineSearch(const std::string& source, const std::string& query) {
  if (onlineBusy()) { setStatus("A request is already running"); return false; }
  if (source != "freesound" && source != "openverse") return false;
  library::Fetcher fetch = fetcher_ ? fetcher_ : library::defaultFetcher();
  const std::string key = connectors_.freesoundKey;
  onlineMessage_ = "Searching...";
  onlineFuture_ = std::async(std::launch::async, [=]() {
    OnlineResult r; r.kind = 1;
    std::string err;
    r.ok = source == "freesound" ? library::searchFreesound(query, key, fetch, r.hits, &err) : library::searchOpenverse(query, fetch, r.hits, &err);
    r.message = r.ok ? (r.hits.empty() ? "No results" : std::to_string(r.hits.size()) + " results") : err;
    return r;
  });
  return true;
}

bool App::onlinePlace(std::size_t i) {
  if (onlineBusy()) { setStatus("A request is already running"); return false; }
  if (i >= onlineHits_.size()) return false;
  if (!session_->track(selTrack_)) { setStatus("Select a track first"); return false; }
  const library::SoundHit hit = onlineHits_[i];
  Downloader down = downloader_ ? downloader_ : Downloader([](const std::string& u, const std::string& d, std::string* e) { return io::httpGetToFile(u, d, e); });
  const std::string work = (fs::path(session_->recordFolder()) / "_online").string();
  const unsigned rate = static_cast<unsigned>(session_->sampleRate());
  onlineTrack_ = selTrack_; onlineAt_ = position();
  onlineMessage_ = "Downloading...";
  onlineFuture_ = std::async(std::launch::async, [=]() {
    OnlineResult r; r.kind = 2; r.hit = hit;
    std::string err;
    std::string safe;
    for (char c : hit.source + "_" + hit.id) safe += (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-') ? c : '_';
    const std::string tmp = (fs::path(work) / (safe + ".mp3")).string();
    if (!down(hit.previewUrl, tmp, &err)) { r.message = "Download failed: " + err; return r; }
    io::StereoClip sc;
    const bool okDecode = io::loadStereoClip(tmp, sc, &err, 120.0);
    std::error_code ec; fs::remove(tmp, ec);
    if (!okDecode) { r.message = "Could not read the sound: " + err; return r; }
    sc = io::resampled(sc, rate);
    r.audio = AudioBuffer(2, sc.frames());
    std::copy(sc.l.begin(), sc.l.end(), r.audio.channel(0)); std::copy(sc.r.begin(), sc.r.end(), r.audio.channel(1));
    r.ok = true;
    return r;
  });
  return true;
}

void App::onlineWait() { if (onlineFuture_.valid()) { onlineFuture_.wait(); onlinePoll(); } }

void App::onlinePoll() {
  if (!onlineFuture_.valid() || onlineFuture_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  OnlineResult r = onlineFuture_.get();
  onlineMessage_ = r.message;
  if (r.kind == 1) { if (r.ok) onlineHits_ = std::move(r.hits); return; }
  if (!r.ok) { setStatus(r.message); return; }
  if (!session_->track(onlineTrack_)) { onlineMessage_ = "The track is gone"; return; }
  std::string err;
  const bool was = deviceRunning_;
  if (was) device_->stop();
  std::string name = r.hit.name;
  const auto dot = name.find_last_of('.');
  if (dot != std::string::npos && dot > 0 && name.size() - dot <= 5) name.resize(dot);
  const int id = session_->addBufferClip(onlineTrack_, name.empty() ? r.hit.source + " " + r.hit.id : name, r.audio, onlineAt_, &err);
  if (was) { std::string e; device_->start(&e); }
  if (id < 0) { onlineMessage_ = "Could not place it: " + err; setStatus(onlineMessage_); return; }
  selClip_ = id;
  std::error_code ec;
  const fs::path credits = fs::path(session_->recordFolder()) / "_online" / "credits.txt";
  fs::create_directories(credits.parent_path(), ec);
  { std::ofstream f(credits, std::ios::app); f << library::creditLine(r.hit) << "\n"; }
  setStatus("Placed \"" + name + "\" (" + (r.hit.licence.empty() ? "check its licence" : r.hit.licence) + (r.hit.commercialOk ? ")" : ", not for commercial use)"));
}

std::vector<std::string> App::libraryCredits() const {
  std::vector<std::string> out;
  std::ifstream f(fs::path(session_->recordFolder()) / "_online" / "credits.txt");
  for (std::string line; std::getline(f, line);) if (!line.empty()) out.push_back(line);
  return out;
}

bool App::exportCredits(const std::string& path) const {
  std::ofstream f(path, std::ios::trunc);
  if (!f) return false;
  f << "Sounds used in this project\n\n";
  for (const auto& l : libraryCredits()) f << l << "\n";
  return static_cast<bool>(f);
}

void App::drawPartners() {
  ImGui::TextWrapped("Splice, Soundly and Pro Sound Effects have no public programming interface. Download sounds in their own apps; here you point Wezt at the folder they are saved in, and the files appear in the Sound Library.");
  for (const auto& p : library::partners()) {
    if (p.kind != library::Kind::Folder) continue;
    ImGui::PushID(p.id.c_str());
    const std::string cur = connectorFolder(p.id);
    ImGui::Text("%s", p.name.c_str());
    ImGui::SameLine(160);
    if (!cur.empty()) ImGui::TextDisabled("%s", cur.c_str());
    else {
      const std::string guess = library::detectFolder(p);
      if (!guess.empty()) { if (ImGui::SmallButton("Use the folder found")) connectorSetFolder(p.id, guess); ImGui::SameLine(); ImGui::TextDisabled("%s", guess.c_str()); }
      else ImGui::TextDisabled("not set");
    }
    ImGui::PopID();
  }
  ImGui::SetNextItemWidth(-style::px(190.f));
  ImGui::InputTextWithHint("##pfolder", "folder of a library (any name below)", partnerFolder_, sizeof partnerFolder_);
  ImGui::SameLine();
  ImGui::SetNextItemWidth(style::px(110.f));
  static char which[24] = "splice";
  ImGui::InputText("##pname", which, sizeof which);
  ImGui::SameLine();
  if (ImGui::Button("Connect")) connectorSetFolder(which, partnerFolder_);
  ImGui::TextDisabled("Name: splice, soundly, prosound, or any name of your own (for example forte or pibox).");
  ImGui::Separator();
  ImGui::TextWrapped("Online search. Freesound needs a free API key (freesound.org); Openverse needs none. Results show their licence; credits are listed in the project.");
  ImGui::SetNextItemWidth(-style::px(1.f));
  if (!partnerKey_[0] && !connectors_.freesoundKey.empty()) std::snprintf(partnerKey_, sizeof partnerKey_, "%s", connectors_.freesoundKey.c_str());
  if (ImGui::InputTextWithHint("##fskey", "Freesound API key", partnerKey_, sizeof partnerKey_, ImGuiInputTextFlags_Password | ImGuiInputTextFlags_EnterReturnsTrue)) connectorSetFreesoundKey(partnerKey_);
  ImGui::SetNextItemWidth(-style::px(250.f));
  const bool enter = ImGui::InputTextWithHint("##pq", "search sounds", partnerQuery_, sizeof partnerQuery_, ImGuiInputTextFlags_EnterReturnsTrue);
  ImGui::BeginDisabled(onlineBusy());
  ImGui::SameLine();
  if (ImGui::Button("Freesound") || enter) { connectorSetFreesoundKey(partnerKey_); onlineSearch("freesound", partnerQuery_); }
  ImGui::SameLine();
  if (ImGui::Button("Openverse")) onlineSearch("openverse", partnerQuery_);
  ImGui::EndDisabled();
  if (!onlineMessage_.empty()) ImGui::TextWrapped("%s", onlineMessage_.c_str());
  if (ImGui::BeginChild("##onlinelist", ImVec2(style::px(0.f), style::px(150.f)), true)) {
    for (std::size_t i = 0; i < onlineHits_.size(); ++i) {
      const auto& h = onlineHits_[i];
      ImGui::PushID(static_cast<int>(i));
      char label[256];
      std::snprintf(label, sizeof label, "%s  (%.1fs, %s, %s)", h.name.c_str(), h.seconds, h.creator.c_str(), h.licence.c_str());
      ImGui::BeginDisabled(onlineBusy());
      if (ImGui::SmallButton("Place")) onlinePlace(i);
      ImGui::EndDisabled();
      ImGui::SameLine();
      ImGui::TextUnformatted(label);
      if (!h.commercialOk) { ImGui::SameLine(); ImGui::TextColored(ImVec4(0.95f, 0.6f, 0.2f, 1.f), "non-commercial"); }
      ImGui::PopID();
    }
  }
  ImGui::EndChild();
  const auto credits = libraryCredits();
  ImGui::TextDisabled("%zu online sound(s) credited in this project", credits.size());
  ImGui::SameLine();
  if (ImGui::SmallButton("Save credits file")) {
    const std::string to = (fs::path(session_->recordFolder()) / "credits.txt").string();
    setStatus(exportCredits(to) ? "Credits saved to " + to : "Could not save the credits");
  }
}


// ---------------------------------------------------------------------------------------------
// Routing Folders
session::BusId App::createFolder(const std::string& name, const std::vector<TrackId>& members) {
  session::BusId b = -1;
  const bool was = deviceRunning_;
  if (was) device_->stop();
  b = session_->createFolder(name, members);
  if (was) { std::string e; device_->start(&e); }
  setStatus(b >= 0 ? "Folder \"" + name + "\" made with " + std::to_string(session_->folderTracks(b).size()) + " tracks" : "Pick at least one track for the folder");
  return b;
}

bool App::dissolveFolder(session::BusId f) {
  const bool was = deviceRunning_;
  if (was) device_->stop();
  const bool ok = session_->dissolveFolder(f);
  if (was) { std::string e; device_->start(&e); }
  setStatus(ok ? "Folder dissolved: its tracks go to the folder's own output" : "That is not a folder");
  return ok;
}

void App::drawRoutingFolders() {
  const auto ids = session_->trackIds();
  ImGui::TextDisabled("Tick tracks, name the folder, make it. A track is in one folder; folders can nest (use the Out box of a folder in the Mix window).");
  if (ImGui::BeginChild("##folderpick", ImVec2(style::px(0.f), style::px(100.f)), true)) {
    for (TrackId id : ids) {
      const session::Track* t = session_->track(id);
      bool on = folderPick_.count(id) != 0;
      if (ImGui::Checkbox((t->name + "##pick" + std::to_string(id)).c_str(), &on)) { if (on) folderPick_.insert(id); else folderPick_.erase(id); }
    }
  }
  ImGui::EndChild();
  ImGui::SetNextItemWidth(style::px(160.f));
  ImGui::InputText("##foldername", folderName_, sizeof folderName_);
  ImGui::SameLine();
  if (ImGui::Button("Make folder from ticked tracks")) { createFolder(folderName_, std::vector<TrackId>(folderPick_.begin(), folderPick_.end())); folderPick_.clear(); }
  ImGui::Separator();
  for (session::BusId f : session_->folderIds()) {
    session::Bus* b = session_->bus(f);
    if (!b) continue;
    ImGui::PushID(f);
    bool open = b->folderOpen;
    if (ImGui::Checkbox("##open", &open)) session_->setFolderOpen(f, open);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(style::px(130.f));
    ImGui::InputText("##nm", &b->name);
    ImGui::SameLine();
    float db = b->strip->gainDb();
    ImGui::SetNextItemWidth(style::px(90.f));
    if (ImGui::DragFloat("##fader", &db, 0.1f, -60.f, 12.f, "%.1f dB")) b->strip->setGainDb(db);
    ImGui::SameLine();
    if (ImGui::SmallButton(b->strip->muted() ? "Unmute" : "Mute")) b->strip->setMute(!b->strip->muted());
    ImGui::SameLine();
    if (ImGui::SmallButton("Add selected")) { if (session_->addToFolder(selTrack_, f)) setStatus("Track added to the folder"); }
    ImGui::SameLine();
    if (ImGui::SmallButton("Remove selected")) { if (session_->folderOf(selTrack_) == f) session_->removeFromFolder(selTrack_); }
    ImGui::SameLine();
    if (ImGui::SmallButton("Dissolve")) { dissolveFolder(f); ImGui::PopID(); break; }
    std::string members;
    for (TrackId t : session_->folderTracks(f)) members += (members.empty() ? "" : ", ") + session_->track(t)->name;
    ImGui::TextDisabled("  %s%s", members.empty() ? "(empty)" : members.c_str(), open ? "" : "   [closed: folded away in the timeline]");
    ImGui::PopID();
  }
  if (session_->folderIds().empty()) ImGui::TextDisabled("No folders yet.");
}


// ---------------------------------------------------------------------------------------------
// Workspace
void App::workspaceScan() {
  std::vector<std::string> dirs = libraryDirs_;
  for (const auto& kv : connectors_.folders) dirs.push_back(kv.second);
  if (!session_->recordFolder().empty()) dirs.push_back(session_->recordFolder());
  workspace_ = library::scanWorkspace(dirs);
}

std::vector<library::WsEntry> App::workspaceList(const std::string& query, library::WsSort by, bool asc) const {
  auto v = library::filterWorkspace(workspace_, query);
  library::sortWorkspace(v, by, asc);
  return v;
}

int App::workspaceUsage(const std::string& path) const {
  std::error_code ec;
  const fs::path want = fs::weakly_canonical(path, ec);
  int n = 0;
  for (auto id : session_->trackIds()) {
    const session::Track* t = const_cast<session::Session&>(*session_).track(id);
    if (!t) continue;
    for (const auto& c : t->source->playlist()) {
      if (c.file.empty()) continue;
      std::error_code e2;
      if (fs::weakly_canonical(c.file, e2) == want) ++n;
    }
  }
  return n;
}

bool App::workspacePreview(const std::string& path, bool on) {
  stemStopPreview();
  if (!on) return true;
  std::string ext = fs::path(path).extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  std::string err;
  const bool was = deviceRunning_;
  if (was) device_->stop();
  const TrackId id = session_->addTrack("Preview", false, {0, 1});
  int clip = -1;
  if (id >= 0) {
    if (ext == ".mp3") {
      io::StereoClip sc;
      if (io::loadStereoClip(path, sc, &err, 120.0)) {
        sc = io::resampled(sc, static_cast<unsigned>(session_->sampleRate()));
        AudioBuffer b(2, sc.frames());
        std::copy(sc.l.begin(), sc.l.end(), b.channel(0)); std::copy(sc.r.begin(), sc.r.end(), b.channel(1));
        clip = session_->addBufferClip(id, fs::path(path).stem().string(), b, 0, &err);
      }
    } else clip = session_->addClipFromFile(id, path, 0, &err);
  }
  if (was) { std::string e; device_->start(&e); }
  if (id < 0 || clip < 0) { if (id >= 0) session_->removeTrack(id); setStatus("Preview: " + (err.empty() ? std::string("cannot read the file") : err)); return false; }
  session_->setSolo(id, true);
  stemPreviewTrack_ = id; stemPreviewIdx_ = 97;
  engine_->transport().locate(0);
  engine_->transport().play();
  return true;
}

bool App::workspaceInsert(const std::string& path, bool onNewTrack) {
  stemStopPreview();
  if (onNewTrack) {
    const bool was = deviceRunning_;
    if (was) device_->stop();
    const TrackId id = session_->addTrack(fs::path(path).stem().string(), false, {0, 1});
    if (was) { std::string e; device_->start(&e); }
    if (id < 0) return false;
    selTrack_ = id;
  }
  return libraryInsert(path);
}

void App::drawWorkspace() {
  if (ImGui::IsWindowAppearing() || (workspace_.empty() && ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_F5))) workspaceScan();
  char q[128];
  std::snprintf(q, sizeof q, "%s", wsQuery_.c_str());
  ImGui::SetNextItemWidth(-style::px(150.f));
  if (ImGui::InputTextWithHint("##wsq", "search: kick  len>2  rate=48000  stereo  mono  ch=2", q, sizeof q)) wsQuery_ = q;
  ImGui::SameLine();
  if (ImGui::Button("Rescan")) workspaceScan();
  ImGui::SameLine();
  if (ImGui::Button("Add folder...")) { libraryAddFolder(wsQuery_); }
  ImGui::SetItemTooltip("Adds the folder named in the search box (a path) to the places searched");
  const auto rows = workspaceList(wsQuery_, static_cast<library::WsSort>(wsSort_), wsAsc_);
  ImGui::TextDisabled("%zu of %zu files in %zu places (your sound folders, partner folders, this project)", rows.size(), workspace_.size(), libraryDirs_.size() + connectors_.folders.size() + 1);
  const float footer = ImGui::GetFrameHeightWithSpacing() * 1.2f;
  if (ImGui::BeginTable("##ws", 6, ImGuiTableFlags_Sortable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp, ImVec2(0, -footer))) {
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_WidthStretch, 3.f);
    ImGui::TableSetupColumn("Length", 0, 1.f);
    ImGui::TableSetupColumn("Rate", 0, 1.f);
    ImGui::TableSetupColumn("Ch", 0, 0.5f);
    ImGui::TableSetupColumn("Size", 0, 1.f);
    ImGui::TableSetupColumn("Used", ImGuiTableColumnFlags_NoSort, 0.6f);
    ImGui::TableHeadersRow();
    if (ImGuiTableSortSpecs* sp = ImGui::TableGetSortSpecs()) if (sp->SpecsDirty && sp->SpecsCount > 0) {
      static const int map[] = {0, 1, 3, 4, 2, 0};   // column -> WsSort (Name, Length, Rate->3, Ch->4, Size->2)
      wsSort_ = map[std::clamp(static_cast<int>(sp->Specs[0].ColumnIndex), 0, 5)];
      wsAsc_ = sp->Specs[0].SortDirection == ImGuiSortDirection_Ascending;
      sp->SpecsDirty = false;
    }
    ImGuiListClipper clip;
    clip.Begin(static_cast<int>(rows.size()));
    while (clip.Step()) for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
      const auto& r = rows[static_cast<std::size_t>(i)];
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      const bool sel = wsSelected_ == r.path;
      if (ImGui::Selectable((r.name + r.ext + "##" + r.path).c_str(), sel, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
        wsSelected_ = r.path;
        if (ImGui::IsMouseDoubleClicked(0)) workspaceInsert(r.path, false);
      }
      ImGui::SetItemTooltip("%s", r.path.c_str());
      ImGui::TableNextColumn(); ImGui::TextUnformatted(r.known ? library::formatDuration(r.seconds).c_str() : "-");
      ImGui::TableNextColumn(); if (r.known) ImGui::Text("%.1f kHz%s", r.rate / 1000.0, r.bits ? (" " + std::to_string(r.bits) + (r.floating ? "f" : "")).c_str() : ""); else ImGui::TextUnformatted("-");
      ImGui::TableNextColumn(); if (r.known) ImGui::Text("%d", r.channels); else ImGui::TextUnformatted("-");
      ImGui::TableNextColumn(); ImGui::Text("%.1f MB", static_cast<double>(r.bytes) / 1048576.0);
      ImGui::TableNextColumn(); { const int n = workspaceUsage(r.path); if (n) ImGui::Text("%d", n); else ImGui::TextDisabled("-"); }
    }
    ImGui::EndTable();
  }
  ImGui::BeginDisabled(wsSelected_.empty());
  if (ImGui::Button(workspacePreviewing() ? "Stop" : "Preview")) workspacePreview(wsSelected_, !workspacePreviewing());
  ImGui::SameLine();
  if (ImGui::Button("Put on selected track")) workspaceInsert(wsSelected_, false);
  ImGui::SameLine();
  if (ImGui::Button("Put on new track")) workspaceInsert(wsSelected_, true);
  ImGui::EndDisabled();
}

}  // namespace wezt::ui
