// Clips window: every clip on every track in one list, and the playlists (alternate takes) of the
// selected track.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <cstdio>
#include <functional>

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"
#include "edit/clip_tools.h"
#include "dsp/elastic.h"
#include "instruments/builtin.h"
#include "session/clip_edit.h"
#include "ui/app.h"
#include "ui/style.h"

#define WEZT_PAUSED(body) do { const bool _was = deviceRunning_; if (_was) device_->stop(); body; std::string _e; if (_was) device_->start(&_e); } while (0)

namespace wezt::ui {

using session::Clip;
using session::TrackId;

std::vector<App::ClipRow> App::clipRows() const {
  std::vector<ClipRow> rows;
  for (TrackId t : session_->trackIds()) {
    const session::Track* tr = session_->track(t);
    for (const Clip& c : tr->source->playlist()) rows.push_back({t, c.id, tr->name, c.name.empty() ? "(unnamed)" : c.name, c.start, c.length, c.gainDb, c.muted, c.locked});
  }
  std::stable_sort(rows.begin(), rows.end(), [](const ClipRow& a, const ClipRow& b) { return a.start < b.start; });
  return rows;
}

namespace {
bool edited(session::Session& s, TrackId t, int clip, const std::function<bool(Clip&)>& f) {
  session::Track* tr = s.track(t);
  if (!tr) return false;
  auto pl = tr->source->playlist();
  for (Clip& c : pl) if (c.id == clip) { if (!f(c)) return false; tr->source->setPlaylist(std::move(pl)); return true; }
  return false;
}
}  // namespace

bool App::renameClip(TrackId t, int clip, const std::string& name) { return edited(*session_, t, clip, [&](Clip& c) { c.name = name; return true; }); }
bool App::muteClip(TrackId t, int clip, bool on) { return edited(*session_, t, clip, [&](Clip& c) { c.muted = on; return true; }); }
bool App::setClipGainDb(TrackId t, int clip, float db) { return edited(*session_, t, clip, [&](Clip& c) { if (c.locked) return false; c.gainDb = std::clamp(db, -60.f, 24.f); return true; }); }
bool App::deleteClip(TrackId t, int clip) {
  session::Track* tr = session_->track(t);
  if (!tr) return false;
  for (const Clip& c : tr->source->playlist()) if (c.id == clip && c.locked) return false;
  const bool ok = session_->removeClip(t, clip);
  if (ok && selClip_ == clip && selTrack_ == t) selClip_ = -1;
  return ok;
}
bool App::locateClip(TrackId t, int clip) {
  session::Track* tr = session_->track(t);
  if (!tr) return false;
  for (const Clip& c : tr->source->playlist()) if (c.id == clip) {
    selectClip(t, clip);
    engine_->transport().locate(c.start);
    setRange(c.start, c.start + c.length);
    return true;
  }
  return false;
}

void App::drawClipsWindow() {
  ImGui::SetNextWindowSize(ImVec2(style::px(720.f), style::px(420.f)), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Clips and Playlists", &showClips_)) { ImGui::End(); return; }
  const double sr = session_->sampleRate();
  auto secs = [&](std::int64_t f) { char b[32]; const double s = static_cast<double>(f) / sr; std::snprintf(b, sizeof b, "%d:%05.2f", static_cast<int>(s / 60), s - 60.0 * static_cast<int>(s / 60)); return std::string(b); };

  // ---- playlists of the selected track ----
  session::Track* sel = session_->track(selTrack_);
  if (sel) {
    ImGui::Text("Playlists of \"%s\":", sel->name.c_str());
    const auto names = session_->playlistNames(selTrack_);
    const std::string live = session_->livePlaylist(selTrack_);
    for (const auto& n : names) {
      ImGui::SameLine();
      const bool isLive = n == live;
      if (isLive) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.25f, 0.5f, 0.85f, 1.f));
      if (ImGui::SmallButton((n + "##pl").c_str()) && !isLive) session_->switchPlaylist(selTrack_, n);
      if (isLive) ImGui::PopStyleColor();
    }
    if (ImGui::SmallButton("New (copy)")) { std::string n = "Take " + std::to_string(names.size() + 1); while (!session_->newPlaylist(selTrack_, n, true)) n += "'"; }
    ImGui::SameLine();
    if (ImGui::SmallButton("New (empty)")) { std::string n = "Take " + std::to_string(names.size() + 1); while (!session_->newPlaylist(selTrack_, n, false)) n += "'"; }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(style::px(120.f));
    ImGui::InputText("##plname", &playlistInput_);
    ImGui::SameLine();
    if (ImGui::SmallButton("Rename live") && !playlistInput_.empty() && session_->renamePlaylist(selTrack_, live, playlistInput_)) playlistInput_.clear();
    ImGui::SameLine();
    const bool haveSel = selEnd_ > selStart_;
    ImGui::TextDisabled(haveSel ? "Comp the selection from:" : "Select a range to comp");
    if (haveSel) for (const auto& n : names) if (n != live) { ImGui::SameLine(); if (ImGui::SmallButton(("<- " + n + "##comp").c_str())) session_->compFromPlaylist(selTrack_, n, selStart_, selEnd_); }
    for (const auto& n : names) if (n != live) { ImGui::SameLine(); if (ImGui::SmallButton(("x " + n + "##del").c_str())) session_->deletePlaylist(selTrack_, n); }
    ImGui::Separator();
  } else ImGui::TextDisabled("Select a track to see its playlists.");

  // ---- all clips ----
  const auto rows = clipRows();
  ImGui::Text("%zu clips", rows.size());
  if (ImGui::BeginTable("clips", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable)) {
    ImGui::TableSetupColumn("Track"); ImGui::TableSetupColumn("Clip"); ImGui::TableSetupColumn("Start", ImGuiTableColumnFlags_WidthFixed, 70.f);
    ImGui::TableSetupColumn("Length", ImGuiTableColumnFlags_WidthFixed, 70.f); ImGui::TableSetupColumn("Gain dB", ImGuiTableColumnFlags_WidthFixed, 80.f);
    ImGui::TableSetupColumn("State", ImGuiTableColumnFlags_WidthFixed, 90.f); ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, 56.f);
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableHeadersRow();
    int delT = -1, delC = -1;
    for (const ClipRow& r : rows) {
      ImGui::PushID(r.track * 100003 + r.clip);
      ImGui::TableNextRow();
      ImGui::TableNextColumn();
      const bool selected = r.track == selTrack_ && r.clip == selClip_;
      if (ImGui::Selectable(r.trackName.c_str(), selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap)) locateClip(r.track, r.clip);
      ImGui::TableNextColumn();
      std::string nm = r.name == "(unnamed)" ? "" : r.name;
      ImGui::SetNextItemWidth(-style::px(1.f));
      if (ImGui::InputTextWithHint("##n", "(unnamed)", &nm, ImGuiInputTextFlags_EnterReturnsTrue)) renameClip(r.track, r.clip, nm);
      ImGui::TableNextColumn(); ImGui::TextUnformatted(secs(r.start).c_str());
      ImGui::TableNextColumn(); ImGui::TextUnformatted(secs(r.length).c_str());
      ImGui::TableNextColumn();
      float g = r.gainDb; ImGui::SetNextItemWidth(-style::px(1.f));
      if (ImGui::DragFloat("##g", &g, 0.1f, -60.f, 24.f, "%.1f")) setClipGainDb(r.track, r.clip, g);
      ImGui::TableNextColumn();
      bool m = r.muted; if (ImGui::Checkbox("mute", &m)) muteClip(r.track, r.clip, m);
      if (r.locked) { ImGui::SameLine(); ImGui::TextDisabled("L"); }
      ImGui::TableNextColumn();
      if (ImGui::SmallButton("Delete") && !r.locked) { delT = r.track; delC = r.clip; }
      ImGui::PopID();
    }
    ImGui::EndTable();
    if (delT >= 0) deleteClip(delT, delC);
  }
  ImGui::End();
}

}  // namespace wezt::ui

// ---- clip effects: offline processing of the selected clip into a new file ----
namespace wezt::ui {

void App::drawClipFxWindow() {
  ImGui::SetNextWindowSize(ImVec2(style::px(400.f), style::px(470.f)), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Clip Effects", &showClipFx_)) { ImGui::End(); return; }
  session::Track* tr = session_->track(selTrack_);
  const bool have = tr && selClip_ >= 0;
  if (!have) ImGui::TextDisabled("Select a clip on the timeline first.");
  else ImGui::TextDisabled("Applies to the selected clip, into a new audio file (the original file stays).");
  ImGui::Separator();
  if (have) {   // clip colour swatches: the first one is the track's own colour
    ImGui::TextDisabled("Colour");
    const int cur = selectedClipColor();
    for (int i = 0; i <= 8; ++i) {
      ImGui::SameLine(0, i == 0 ? 8.f : 3.f);
      const ImVec2 p = ImGui::GetCursorScreenPos();
      ImGui::PushID(i);
      if (ImGui::InvisibleButton("##col", ImVec2(style::px(18.f), style::px(16.f)))) setClipColor(selTrack_, selClip_, i);
      ImGui::PopID();
      ImDrawList* dl = ImGui::GetWindowDrawList();
      dl->AddRectFilled(p, ImVec2(p.x + 18, p.y + 16), style::clipColor(i, style::trackColor(selTrack_)), 3.f);
      if (i == 0) dl->AddText(ImVec2(p.x + 5, p.y + 1), 0xFF101010, "T");
      if (i == cur) dl->AddRect(p, ImVec2(p.x + 18, p.y + 16), 0xFFFFFFFF, 3.f, 0, 2.f);
    }
  }
  ImGui::Separator();
  auto run = [&](const char* tag, const char* done, const std::function<bool(AudioBuffer&, double, std::string*)>& fn, bool follow = false) {
    std::string err;
    bool ok = false;
    WEZT_PAUSED(ok = session_->processClip(selTrack_, selClip_, tag, fn, &err, follow));
    setStatus(ok ? std::string(done) : "Clip effect: " + err);
  };
  ImGui::BeginDisabled(!have);
  if (ImGui::Button("Normalize to -1 dBFS", ImVec2(-1, 0)))
    run("norm", "Clip normalized", [](AudioBuffer& b, double, std::string* e) {
      float pk = 0.f;
      for (std::size_t c = 0; c < b.channels; ++c) for (std::size_t i = 0; i < b.frames; ++i) pk = std::max(pk, std::fabs(b.channel(c)[i]));
      if (pk < 1e-6f) { if (e) *e = "the clip is silent"; return false; }
      const float g = std::pow(10.f, -1.f / 20.f) / pk;
      for (std::size_t c = 0; c < b.channels; ++c) for (std::size_t i = 0; i < b.frames; ++i) b.channel(c)[i] *= g;
      return true;
    });
  if (ImGui::Button("Reverse", ImVec2(-1, 0)))
    run("rev", "Clip reversed", [](AudioBuffer& b, double, std::string*) { for (std::size_t c = 0; c < b.channels; ++c) std::reverse(b.channel(c), b.channel(c) + b.frames); return true; });
  if (ImGui::Button("Invert polarity", ImVec2(-1, 0)))
    run("inv", "Polarity inverted", [](AudioBuffer& b, double, std::string*) { for (std::size_t c = 0; c < b.channels; ++c) for (std::size_t i = 0; i < b.frames; ++i) b.channel(c)[i] = -b.channel(c)[i]; return true; });
  ImGui::SetNextItemWidth(style::px(160.f));
  ImGui::SliderFloat("##fxgain", &clipFxGainDb_, -24.f, 24.f, "%.1f dB");
  ImGui::SameLine();
  if (ImGui::Button("Apply gain")) {
    const float db = clipFxGainDb_;
    run("gain", "Gain applied", [db](AudioBuffer& b, double, std::string*) { const float g = std::pow(10.f, db / 20.f); for (std::size_t c = 0; c < b.channels; ++c) for (std::size_t i = 0; i < b.frames; ++i) b.channel(c)[i] *= g; return true; });
  }
  ImGui::Separator();
  ImGui::TextDisabled("Time and pitch (Elastic Audio)");
  {
    const char* modes[] = {"Polyphonic", "Rhythmic", "Monophonic", "Varispeed (pitch follows)"};
    ImGui::SetNextItemWidth(style::px(200.f));
    ImGui::Combo("mode##fxm", &clipFxMode_, modes, 4);
    const auto mode = static_cast<dsp::ElasticMode>(clipFxMode_);
    auto stretch = [&](double ratio, const char* done) {
      run("stretch", done, [ratio, mode](AudioBuffer& b, double rate, std::string* e) {
        AudioBuffer out = dsp::elasticStretch(b, ratio, mode, rate);
        if (out.frames == 0) { if (e) *e = "the stretch is out of range (0.05x to 20x)"; return false; }
        b = std::move(out);
        return true;
      }, true);
    };
    ImGui::SetNextItemWidth(style::px(160.f));
    ImGui::SliderFloat("##fxst", &clipFxStretchPct_, 25.f, 400.f, "length %.0f %%");
    ImGui::SameLine();
    if (ImGui::Button("Stretch")) stretch(static_cast<double>(clipFxStretchPct_) / 100.0, "Clip stretched");
    ImGui::SetNextItemWidth(style::px(100.f));
    ImGui::DragFloat("##fxbpm", &clipFxSrcBpm_, 0.5f, 30.f, 300.f, "%.1f bpm");
    ImGui::SameLine();
    if (ImGui::Button("Fit to project tempo")) stretch(static_cast<double>(clipFxSrcBpm_) / static_cast<double>(std::max(20.f, tempo_)), "Clip fitted to the project tempo");
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The clip was played at the tempo on the left; stretch it to the project tempo, same pitch.");
    ImGui::SetNextItemWidth(style::px(160.f));
    ImGui::SliderFloat("##fxsemi", &clipFxSemis_, -12.f, 12.f, "%.1f semitones");
    ImGui::SameLine();
    if (ImGui::Button("Shift pitch")) {
      const double semis = static_cast<double>(clipFxSemis_);
      run("pitch", "Pitch shifted", [semis, mode](AudioBuffer& b, double rate, std::string* e) {
        AudioBuffer out = dsp::elasticPitch(b, semis, mode, rate);
        if (out.frames == 0) { if (e) *e = "could not shift the pitch"; return false; }
        b = std::move(out);
        return true;
      });
    }
  }
  ImGui::Separator();
  ImGui::TextDisabled("Wezt effects, with your settings (offline, like AudioSuite)");
  drawOfflineEffectPanel(have);
  ImGui::EndDisabled();
  ImGui::End();
}

}  // namespace wezt::ui

namespace wezt::ui {

// Runs `b` through a built-in effect with the given normalized parameters, in place, dropping the effect's latency.
static bool runBuiltinOffline(AudioBuffer& b, double rate, const std::string& name, const std::vector<std::pair<unsigned, double>>& params, std::string* err) {
  plugins::PluginDescriptor d; d.name = name; d.format = plugins::Format::Builtin; d.bitness = 64;
  auto fx = instruments::makeBuiltin(d);
  if (!fx) { if (err) *err = "cannot build " + name; return false; }
  for (const auto& p : params) fx->setParameterNormalized(p.first, std::clamp(p.second, 0.0, 1.0));
  constexpr std::size_t kBlock = 256;
  fx->prepare(rate, kBlock);
  const std::size_t lat = fx->latencySamples();
  const unsigned chans = static_cast<unsigned>(std::max<std::size_t>(2, b.channels));
  AudioBuffer in(chans, kBlock), out(chans, kBlock), res(b.channels, b.frames);
  for (std::size_t pos = 0; pos < b.frames + lat; pos += kBlock) {   // run past the end so the latency can be dropped
    for (unsigned c = 0; c < chans; ++c) for (std::size_t i = 0; i < kBlock; ++i) { const std::size_t k = pos + i; in.channel(c)[i] = k < b.frames ? b.channel(std::min<std::size_t>(c, b.channels - 1))[k] : 0.f; }
    fx->process(in, out);
    for (std::size_t c = 0; c < b.channels; ++c) for (std::size_t i = 0; i < kBlock; ++i) { const std::size_t k = pos + i; if (k >= lat && k - lat < b.frames) res.channel(c)[k - lat] = out.channel(c)[i]; }
  }
  for (std::size_t c = 0; c < b.channels; ++c) std::copy(res.channel(c), res.channel(c) + b.frames, b.channel(c));
  return true;
}

std::vector<plugins::ParamInfo> App::offlineEffectParameters(const std::string& name) const {
  plugins::PluginDescriptor d; d.name = name; d.format = plugins::Format::Builtin; d.bitness = 64;
  auto fx = instruments::makeBuiltin(d);
  std::vector<plugins::ParamInfo> out;
  if (!fx) return out;
  for (auto& p : fx->parameters()) if (!p.hidden) out.push_back(p);
  return out;
}

// Applies a built-in effect with chosen settings to the selected clip, or to every clip on the selected track. Each clip becomes a new
// file; the whole thing is one undo step per clip. Returns how many clips were processed.
int App::applyOfflineEffect(const std::string& name, const std::vector<std::pair<unsigned, double>>& params, bool wholeTrack) {
  session::Track* t = session_->track(selTrack_);
  if (!t) { setStatus("Select a track first"); return 0; }
  std::vector<int> ids;
  if (wholeTrack) { for (const auto& c : t->source->playlist()) if (c.audio) ids.push_back(c.id); }
  else if (selClip_ >= 0) ids.push_back(selClip_);
  if (ids.empty()) { setStatus("Select a clip on the timeline first"); return 0; }
  int done = 0;
  std::string err, last;
  for (int id : ids) {
    bool ok = false;
    WEZT_PAUSED(ok = session_->processClip(selTrack_, id, "fx", [&](AudioBuffer& b, double rate, std::string* e) { return runBuiltinOffline(b, rate, name, params, e); }, &err));
    if (ok) ++done; else last = err;
  }
  setStatus(done ? name + " applied to " + std::to_string(done) + (done == 1 ? " clip" : " clips") : "Clip effect: " + last);
  return done;
}

// Plays the first few seconds of the selected clip through the effect, on a throwaway soloed track; the clip itself is not changed.
bool App::previewOfflineEffect(const std::string& name, const std::vector<std::pair<unsigned, double>>& params, bool on) {
  stemStopPreview();
  if (!on) return true;
  session::Track* t = session_->track(selTrack_);
  const session::Clip* clip = nullptr;
  std::vector<session::Clip> list;
  if (t) { list = t->source->playlist(); for (const auto& c : list) if (c.id == selClip_ && c.audio) clip = &c; }
  if (!clip) { setStatus("Select an audio clip first"); return false; }
  const std::int64_t avail = static_cast<std::int64_t>(clip->audio->frames);
  const std::int64_t from = std::clamp<std::int64_t>(clip->offset, 0, avail);
  const std::int64_t len = std::min<std::int64_t>(std::clamp<std::int64_t>(clip->length, 0, avail - from), static_cast<std::int64_t>(session_->sampleRate() * 5));
  if (len <= 0) { setStatus("The clip is empty"); return false; }
  AudioBuffer b(static_cast<unsigned>(std::min<std::size_t>(2, clip->audio->channels)), static_cast<std::size_t>(len));
  for (std::size_t c = 0; c < b.channels; ++c) std::copy(clip->audio->channel(c) + from, clip->audio->channel(c) + from + len, b.channel(c));
  std::string err;
  if (!runBuiltinOffline(b, session_->sampleRate(), name, params, &err)) { setStatus("Preview: " + err); return false; }
  bool ok = false;
  TrackId id = -1;
  WEZT_PAUSED({
    id = session_->addTrack("Effect preview", false, {0, 1});
    ok = id >= 0 && session_->addBufferClip(id, "effect_preview", b, 0, &err) > 0;
  });
  if (!ok) { if (id >= 0) session_->removeTrack(id); setStatus("Preview: " + err); return false; }
  session_->setSolo(id, true);
  stemPreviewTrack_ = id; stemPreviewIdx_ = 98;
  engine_->transport().locate(0);
  engine_->transport().play();
  return true;
}

void App::drawOfflineEffectPanel(bool have) {
  std::vector<std::string> names;
  for (const auto& e : instruments::builtinPlugins()) if (!e.second) names.push_back(e.first);
  if (names.empty()) return;
  offlineFxIndex_ = std::clamp(offlineFxIndex_, 0, static_cast<int>(names.size()) - 1);
  ImGui::SetNextItemWidth(style::px(220.f));
  if (ImGui::BeginCombo("##offfx", names[static_cast<std::size_t>(offlineFxIndex_)].c_str())) {
    for (std::size_t i = 0; i < names.size(); ++i) if (ImGui::Selectable(names[i].c_str(), static_cast<int>(i) == offlineFxIndex_)) { offlineFxIndex_ = static_cast<int>(i); offlineFxParams_.clear(); }
    ImGui::EndCombo();
  }
  const std::string& name = names[static_cast<std::size_t>(offlineFxIndex_)];
  const auto infos = offlineEffectParameters(name);
  if (offlineFxParams_.size() != infos.size()) { offlineFxParams_.clear(); for (const auto& p : infos) offlineFxParams_.push_back(static_cast<float>(p.defaultNormalized)); }
  plugins::PluginDescriptor d; d.name = name; d.format = plugins::Format::Builtin; d.bitness = 64;
  auto probe = instruments::makeBuiltin(d);
  std::vector<std::pair<unsigned, double>> params;
  for (std::size_t i = 0; i < infos.size(); ++i) {
    float v = offlineFxParams_[i];
    const std::string text = probe ? probe->parameterText(infos[i].id, static_cast<double>(v)) : std::string();
    ImGui::SetNextItemWidth(style::px(170.f));
    ImGui::PushID(static_cast<int>(i));
    if (ImGui::SliderFloat(infos[i].name.c_str(), &v, 0.f, 1.f, text.empty() ? "%.2f" : text.c_str())) offlineFxParams_[i] = v;
    ImGui::PopID();
    params.push_back({infos[i].id, static_cast<double>(offlineFxParams_[i])});
  }
  ImGui::BeginDisabled(!have);
  if (ImGui::Button(stemPreviewing() == 98 ? "Stop preview" : "Preview (5 s)")) previewOfflineEffect(name, params, stemPreviewing() != 98);
  ImGui::SameLine();
  if (ImGui::Button("Apply to clip")) applyOfflineEffect(name, params, false);
  ImGui::SameLine();
  if (ImGui::Button("Apply to every clip on the track")) applyOfflineEffect(name, params, true);
  ImGui::EndDisabled();
  if (ImGui::Button("Reset settings")) offlineFxParams_.clear();
}

}  // namespace wezt::ui

namespace wezt::ui {

bool App::trimClipEdge(session::TrackId trackId, int clipId, bool startEdge, std::int64_t newPos) {
  session::Track* t0 = session_->track(trackId);
  if (!t0) return false;
  const std::vector<Clip> before = t0->source->playlist();
  if (!trimClipEdgeNoUndo(trackId, clipId, startEdge, newPos)) return false;
  const std::vector<Clip> after = t0->source->playlist();
  edit::UndoStep st;
  st.label = trimMode_ == TrimMode::Time ? "Time trim" : trimMode_ == TrimMode::Loop ? "Loop trim" : "Trim clip";
  auto restore = [this, trackId](const std::vector<Clip>& list) { if (session::Track* t = session_->track(trackId)) t->source->setPlaylist(list); };
  st.undo = [restore, before] { restore(before); };
  st.redo = [restore, after] { restore(after); };
  undo_.record(std::move(st));
  return true;
}

bool App::trimClipEdgeNoUndo(session::TrackId trackId, int clipId, bool startEdge, std::int64_t newPos) {
  session::Track* t = session_->track(trackId);
  if (!t) return false;
  auto list = t->source->playlist();
  Clip* c = nullptr;
  for (auto& k : list) if (k.id == clipId) c = &k;
  if (!c) return false;
  if (c->locked) { setStatus("The clip is locked"); return false; }
  const std::int64_t s0 = c->start, e0 = c->start + c->length;
  // the standard trim: the audio stays where it is on the timeline
  auto standard = [&]() {
    if (startEdge) {
      const std::int64_t ns = std::clamp<std::int64_t>(newPos, s0 - c->offset, e0 - 64);
      c->offset += ns - s0; c->length = e0 - ns; c->start = ns;
    } else {
      const std::int64_t room = c->audio ? static_cast<std::int64_t>(c->audio->frames) - c->offset : c->length;
      c->length = std::clamp<std::int64_t>(newPos - s0, 64, std::max<std::int64_t>(64, room));
    }
    t->source->setPlaylist(std::move(list));
    return true;
  };
  if (trimMode_ == TrimMode::Standard) return standard();
  if (trimMode_ == TrimMode::Loop) {
    std::vector<Clip> extra;
    Clip orig = *c;
    if (!session::loopTrim(orig, startEdge, newPos, extra)) return standard();   // inward: an ordinary trim
    *c = orig;
    for (auto& e : extra) { e.id = t->nextClipId++; list.push_back(std::move(e)); }
    const int n = static_cast<int>(extra.size());
    t->source->setPlaylist(std::move(list));
    setStatus("Looped the clip " + std::to_string(n) + (n == 1 ? " more time" : " more times"));
    return true;
  }
  // Time: the clip's audio is stretched to fill the new length
  if (!c->audio) { setStatus("The clip has no audio"); return false; }
  const std::int64_t oldLen = c->length;
  const std::int64_t want = startEdge ? e0 - newPos : newPos - s0;
  if (want < 64) { setStatus("The clip would be too short"); return false; }
  const double ratio = std::clamp(static_cast<double>(want) / static_cast<double>(oldLen), 0.25, 4.0);
  if (std::fabs(ratio - 1.0) < 1e-4) return true;
  const dsp::ElasticMode mode = trimElastic_;
  std::string err;
  bool ok = false;
  WEZT_PAUSED(ok = session_->processClip(trackId, clipId, "time", [&](AudioBuffer& b, double rate, std::string*) { b = dsp::elasticStretch(b, ratio, mode, rate); return true; }, &err, true));
  if (!ok) { setStatus("Time trim: " + err); return false; }
  // the clip now has the stretched length; put its edges where they belong
  list = t->source->playlist();
  for (auto& k : list) if (k.id == clipId) {
    k.length = std::min<std::int64_t>(k.length, static_cast<std::int64_t>(k.audio ? k.audio->frames : 0));
    if (startEdge) k.start = e0 - k.length;
    else k.start = s0;
  }
  t->source->setPlaylist(std::move(list));
  char msg[80];
  std::snprintf(msg, sizeof msg, "Time trim: clip stretched to %.0f%%", ratio * 100.0);
  setStatus(msg);
  return true;
}

void App::drawSpecialPasteWindow() {
  ImGui::SetNextWindowSize(ImVec2(style::px(330.f), style::px(190.f)), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Special Paste", &showSpecialPaste_)) { ImGui::End(); return; }
  ImGui::TextDisabled(clipboard_.empty() ? "The clipboard is empty: copy a clip or a range first." : "Pastes at the playhead on the selected track.");
  ImGui::SetNextItemWidth(style::px(120.f)); ImGui::InputInt("copies", &specialRepeats_);
  specialRepeats_ = std::clamp(specialRepeats_, 1, 200);
  ImGui::SetNextItemWidth(style::px(120.f)); ImGui::InputDouble("gap (s)", &specialGap_, 0.1, 1.0, "%.3f");
  specialGap_ = std::max(0.0, specialGap_);
  ImGui::Checkbox("Merge with what is underneath", &specialMerge_);
  ImGui::BeginDisabled(clipboard_.empty());
  if (ImGui::Button("Paste", ImVec2(style::px(100.f), style::px(0.f)))) pasteSpecial(specialRepeats_, specialGap_, specialMerge_);
  ImGui::EndDisabled();
  ImGui::End();
}

void App::drawSpotWindow() {
  ImGui::SetNextWindowSize(ImVec2(style::px(340.f), style::px(210.f)), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Spot", &showSpot_)) { ImGui::End(); return; }
  const session::Track* t = session_->track(spotTrack_);
  const session::Clip* clip = nullptr;
  std::vector<session::Clip> list;
  if (t) { list = t->source->playlist(); for (const auto& c : list) if (c.id == spotClip_) clip = &c; }
  if (!clip) { ImGui::TextDisabled("The clip is gone."); ImGui::End(); return; }
  const double sr = session_->sampleRate();
  ImGui::Text("%s", clip->name.empty() ? "clip" : clip->name.c_str());
  ImGui::TextDisabled("length %.3f s, now starts at %.3f s", static_cast<double>(clip->length) / sr, static_cast<double>(clip->start) / sr);
  ImGui::SetNextItemWidth(style::px(140.f)); ImGui::InputDouble("start (s)", &spotSeconds_, 0.01, 1.0, "%.3f");
  spotSeconds_ = std::max(0.0, spotSeconds_);
  if (ImGui::Button("Playhead")) spotSeconds_ = static_cast<double>(position()) / sr;
  ImGui::SameLine();
  if (ImGui::Button("Selection start")) spotSeconds_ = static_cast<double>(std::min(selStart_, selEnd_)) / sr;
  ImGui::SameLine();
  if (ImGui::Button("Session start")) spotSeconds_ = 0.0;
  if (ImGui::Button("Spot", ImVec2(style::px(100.f), style::px(0.f)))) {
    if (spotClip(spotTrack_, spotClip_, static_cast<std::int64_t>(std::llround(spotSeconds_ * sr)))) setStatus("Clip spotted to " + std::to_string(spotSeconds_) + " s");
  }
  ImGui::End();
}

}  // namespace wezt::ui

namespace wezt::ui {

void App::drawTimeOpsWindow() {
  ImGui::SetNextWindowSize(ImVec2(style::px(360.f), style::px(200.f)), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Time Operations", &showTimeOps_)) { ImGui::End(); return; }
  const double sr = session_->sampleRate();
  ImGui::TextDisabled("Affects every track, its automation and the markers.");
  ImGui::SetNextItemWidth(style::px(120.f)); ImGui::InputDouble("length (s)", &timeOpsLen_, 0.1, 1.0, "%.3f");
  timeOpsLen_ = std::max(0.0, timeOpsLen_);
  ImGui::SameLine();
  if (selEnd_ > selStart_ && ImGui::Button("Use selection")) timeOpsLen_ = static_cast<double>(selEnd_ - selStart_) / sr;
  const std::int64_t at = selEnd_ > selStart_ ? selStart_ : position();
  if (ImGui::Button("Insert time", ImVec2(style::px(150.f), style::px(0.f)))) insertTime(at, static_cast<std::int64_t>(std::llround(timeOpsLen_ * sr)));
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Opens a gap at the start of the selection (or at the playhead) and moves everything after it later.");
  ImGui::SameLine();
  ImGui::BeginDisabled(selEnd_ <= selStart_);
  if (ImGui::Button("Cut time", ImVec2(style::px(150.f), style::px(0.f)))) cutTime(selStart_, selEnd_);
  ImGui::EndDisabled();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Removes the selected range from every track and closes the gap.");
  ImGui::End();
}

}  // namespace wezt::ui

namespace wezt::ui {

std::vector<App::ProjectEntry> App::scanProjects(const std::string& dir) {
  namespace fs = std::filesystem;
  std::vector<ProjectEntry> rows;
  std::error_code ec;
  if (dir.empty() || !fs::is_directory(dir, ec)) return rows;
  const fs::path root(dir);
  for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
    if (it.depth() > 3) { it.disable_recursion_pending(); continue; }
    std::error_code e2;
    if (!it->is_regular_file(e2) || it->path().extension() != ".wezt") continue;
    ProjectEntry r;
    r.path = it->path().string();
    r.name = it->path().stem().string();
    r.bytes = it->file_size(e2);
    r.modified = static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::seconds>(it->last_write_time(e2).time_since_epoch()).count());
    rows.push_back(std::move(r));
  }
  std::sort(rows.begin(), rows.end(), [](const ProjectEntry& a, const ProjectEntry& b) { return a.modified != b.modified ? a.modified > b.modified : a.name < b.name; });
  return rows;
}

void App::scanBrowser() {
  if (browserDir_.empty()) {
    const std::string last = prefs_.recent.empty() ? std::string() : prefs_.recent.front();
    browserDir_ = last.empty() ? std::filesystem::current_path().string() : std::filesystem::path(last).parent_path().string();
  }
  browserRows_ = scanProjects(browserDir_);
}

void App::drawBrowserWindow() {
  ImGui::SetNextWindowSize(ImVec2(style::px(520.f), style::px(360.f)), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Project Browser", &showBrowser_)) { ImGui::End(); return; }
  char buf[512];
  std::snprintf(buf, sizeof buf, "%s", browserDir_.c_str());
  ImGui::SetNextItemWidth(-style::px(70.f));
  if (ImGui::InputText("##bdir", buf, sizeof buf, ImGuiInputTextFlags_EnterReturnsTrue)) setBrowserFolder(buf);
  else browserDir_ = buf;
  ImGui::SameLine();
  if (ImGui::Button("Scan")) scanBrowser();
  ImGui::TextDisabled("%zu sessions in this folder and the three levels below it. Double-click to open.", browserRows_.size());
  if (ImGui::BeginChild("##brows", ImVec2(style::px(0.f), style::px(0.f)), true)) {
    for (const auto& r : browserRows_) {
      char when[32] = "";
      const std::time_t tt = static_cast<std::time_t>(r.modified);
      if (const std::tm* tmv = std::localtime(&tt)) std::strftime(when, sizeof when, "%Y-%m-%d %H:%M", tmv);
      const std::string label = r.name + "   " + when + "   " + std::to_string(r.bytes / 1024 + 1) + " KB##" + r.path;
      if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick) && ImGui::IsMouseDoubleClicked(0)) {
        openFileAction("open"); dialogPath_ = r.path;
        showBrowser_ = false;
      }
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", r.path.c_str());
    }
    if (browserRows_.empty()) ImGui::TextDisabled("No .wezt sessions here.");
  }
  ImGui::EndChild();
  ImGui::End();
}

}  // namespace wezt::ui

namespace wezt::ui {

std::vector<App::RenameLine> App::batchRenamePreview(const edit::RenameSpec& spec, RenameScope scope) const {
  std::vector<RenameLine> lines;
  std::vector<TrackId> tracks;
  if (scope == RenameScope::SelectedTrack) { if (session_->track(selTrack_)) tracks.push_back(selTrack_); }
  else tracks = session_->trackIds();
  std::vector<std::pair<TrackId, Clip>> items;
  for (TrackId t : tracks) {
    for (const Clip& c : session_->track(t)->source->playlist()) {
      if (scope == RenameScope::Range && !(selEnd_ > selStart_ && c.start >= selStart_ && c.start < selEnd_)) continue;
      items.emplace_back(t, c);
    }
  }
  std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.second.start < b.second.start; });   // numbered in timeline order
  int i = 0;
  for (const auto& it : items) {
    const std::string from = it.second.name;
    lines.push_back({it.first, it.second.id, from, edit::renameOne(from, spec, i++)});
  }
  return lines;
}

App::RenameResult App::batchRename(const edit::RenameSpec& spec, RenameScope scope, bool files) {
  namespace fs = std::filesystem;
  RenameResult res;
  const auto lines = batchRenamePreview(spec, scope);
  std::error_code ec;
  const fs::path audioDir = fs::weakly_canonical(fs::path(session_->recordFolder()), ec);
  std::map<std::string, std::string> movedFiles;   // old path -> new path, so clips that share a file keep sharing it
  for (const auto& ln : lines) {
    session::Track* tr = session_->track(ln.track);
    if (!tr) continue;
    const std::string newName = ln.to.empty() ? ln.from : ln.to;
    std::string newFile;
    const Clip* cur = nullptr;
    auto pl = tr->source->playlist();
    for (const Clip& c : pl) if (c.id == ln.clip) cur = &c;
    if (!cur) continue;
    if (cur->locked) { ++res.skipped; continue; }
    std::string oldFile = cur->file;
    if (files && !oldFile.empty()) {
      auto done = movedFiles.find(oldFile);
      if (done != movedFiles.end()) newFile = done->second;
      else {
        const fs::path op = fs::weakly_canonical(fs::path(oldFile), ec);
        const bool inside = !audioDir.empty() && op.string().rfind(audioDir.string(), 0) == 0 && fs::is_regular_file(op, ec);
        if (inside) {
          const std::string stem = edit::safeFileStem(newName);
          fs::path target = op.parent_path() / (stem + op.extension().string());
          if (target != op) {
            for (int n = 2; fs::exists(target, ec); ++n) target = op.parent_path() / (stem + "_" + std::to_string(n) + op.extension().string());
            fs::rename(op, target, ec);
            if (!ec) { newFile = target.string(); movedFiles[oldFile] = newFile; ++res.files; }
            else { ++res.skipped; newFile.clear(); }
          }
        }
      }
    }
    const bool nameChanged = newName != cur->name;
    if (!nameChanged && newFile.empty()) continue;
    WEZT_PAUSED(edited(*session_, ln.track, ln.clip, [&](Clip& c) { c.name = newName; if (!newFile.empty()) c.file = newFile; return true; }));
    if (nameChanged) ++res.clips;
  }
  // other clips that point at a file that has just moved (not part of the batch) keep working
  if (!movedFiles.empty()) {
    for (TrackId t : session_->trackIds()) {
      session::Track* tr = session_->track(t);
      auto pl = tr->source->playlist();
      bool any = false;
      for (Clip& c : pl) { auto it = movedFiles.find(c.file); if (it != movedFiles.end()) { c.file = it->second; any = true; } }
      if (any) tr->source->setPlaylist(std::move(pl));
    }
    undo_.clear();   // older undo steps would put the old file names back
  }
  res.message = "Renamed " + std::to_string(res.clips) + " clip(s)" + (files ? " and " + std::to_string(res.files) + " file(s)" : "") + (res.skipped ? ", skipped " + std::to_string(res.skipped) + " (locked or file in use)" : "");
  setStatus(res.message);
  return res;
}

void App::drawBatchRenameWindow() {
  ImGui::SetNextWindowSize(ImVec2(style::px(520.f), style::px(440.f)), ImGuiCond_FirstUseEver);
  if (!ImGui::Begin("Batch Rename", &showBatchRename_)) { ImGui::End(); return; }
  edit::RenameSpec& sp = renameSpec_;
  auto field = [&](const char* label, int slot, std::string& dst) {
    ImGui::SetNextItemWidth(style::px(220.f));
    if (ImGui::InputText(label, renameBuf_[slot], sizeof renameBuf_[slot])) dst = renameBuf_[slot];
  };
  ImGui::SetNextItemWidth(style::px(200.f));
  ImGui::Combo("Clips", &renameScope_, "Selected track\0All tracks\0Inside the selected range\0");
  field("New name (replaces)", 0, sp.base);
  field("Find", 1, sp.find); ImGui::SameLine(); ImGui::Checkbox("Match case", &sp.matchCase);
  field("Replace with", 2, sp.replace);
  field("Prefix", 3, sp.prefix);
  field("Suffix", 4, sp.suffix);
  int letters = static_cast<int>(sp.letters);
  ImGui::SetNextItemWidth(style::px(120.f));
  if (ImGui::Combo("Letters", &letters, "Keep\0UPPER\0lower\0")) sp.letters = static_cast<edit::RenameSpec::Case>(letters);
  bool numbering = sp.numberStart >= 0;
  if (ImGui::Checkbox("Number", &numbering)) sp.numberStart = numbering ? 1 : -1;
  if (numbering) { ImGui::SameLine(); ImGui::SetNextItemWidth(style::px(80.f)); ImGui::InputInt("from", &sp.numberStart, 0); sp.numberStart = std::max(0, sp.numberStart); ImGui::SameLine(); ImGui::SetNextItemWidth(style::px(80.f)); ImGui::InputInt("digits", &sp.numberDigits, 0); sp.numberDigits = std::clamp(sp.numberDigits, 1, 6); }
  ImGui::Checkbox("Also rename the audio files on disk (cannot be undone)", &renameFiles_);
  const auto lines = batchRenamePreview(sp, static_cast<RenameScope>(renameScope_));
  ImGui::Separator();
  if (ImGui::BeginChild("##renprev", ImVec2(0, -34), true)) {
    int shown = 0;
    for (const auto& l : lines) { if (++shown > 200) break; ImGui::TextUnformatted((l.from + "  ->  " + l.to).c_str()); }
    if (lines.empty()) ImGui::TextDisabled("No clips in this scope.");
  }
  ImGui::EndChild();
  if (ImGui::Button("Rename", ImVec2(style::px(120.f), style::px(0.f)))) batchRename(sp, static_cast<RenameScope>(renameScope_), renameFiles_);
  ImGui::SameLine(); ImGui::TextDisabled("%zu clip(s)", lines.size());
  ImGui::End();
}

}  // namespace wezt::ui
