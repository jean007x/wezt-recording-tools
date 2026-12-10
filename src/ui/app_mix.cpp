// Mix window: channel strips with inserts, sends, pan, fader, meters.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>

#include "ui/app.h"
#include "ui/style.h"

namespace wezt::ui {
using session::BusId;
using session::TrackId;

namespace {
ImU32 col(float r, float g, float b, float a = 1.f) { return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, a)); }
bool toggle(const char* label, bool on, ImVec4 c, ImVec2 size) {
  if (on) { ImGui::PushStyleColor(ImGuiCol_Button, c); ImGui::PushStyleColor(ImGuiCol_ButtonHovered, c); }
  const bool p = ImGui::Button(label, size);
  if (on) ImGui::PopStyleColor(2);
  return p;
}
}  // namespace

void App::drawMix() {
  const float stripW = style::px(112.f);
  const auto ids = session_->trackIds();
  const auto busIds = session_->busIds();
  {   // meter type: peak, VU, or a K-System scale
    static const char* kModes[] = {"Peak", "VU", "K-20", "K-14", "K-12"};
    int mode = static_cast<int>(meterMode());
    ImGui::TextDisabled("Meters");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(style::px(90.f));
    if (ImGui::Combo("##metermode", &mode, kModes, 5)) setMeterMode(static_cast<MeterMode>(mode));
    if (meterMode() == MeterMode::Vu) {
      ImGui::SameLine();
      int ref = vuReferenceDb();
      ImGui::SetNextItemWidth(style::px(150.f));
      if (ImGui::SliderInt("0 VU =##vuref", &ref, -24, -12, "%d dBFS")) setVuReferenceDb(ref);
    }
    ImGui::SameLine();
    ImGui::TextDisabled(meterMode() == MeterMode::Peak ? "sample peak" : meterMode() == MeterMode::Vu ? "average level, 300 ms needle" : "RMS, 0 is 20/14/12 dB below full scale");
  }
  ImGui::BeginChild("##mixscroll", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
  auto drawStrip = [&](const char* title, session::Strip* strip, session::Track* track, TrackId tid, BusId bid, bool isMaster) {
    const bool isBus = !track;
    ImGui::PushID(isMaster ? 9999 : isBus ? 5000 + bid : tid);
    ImGui::BeginChild("strip", ImVec2(stripW, 0), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
    const ImU32 sc = track ? style::trackColor(tid) : isMaster ? 0xFF3A3AE0 : 0xFFA8A8A0;
    {
      ImDrawList* d = ImGui::GetWindowDrawList();
      const ImVec2 wp = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
      style::vgrad(d, wp, ImVec2(wp.x + ws.x, wp.y + ws.y), col(0.19f, 0.195f, 0.21f), col(0.125f, 0.13f, 0.14f));
      style::vgrad(d, wp, ImVec2(wp.x + ws.x, wp.y + 12.f), style::shade(sc, 1.15f), style::shade(sc, 0.7f));
    }
    ImGui::Dummy(ImVec2(0, style::px(8.f)));
    const bool selected = track && tid == selTrack_;
    if (selected) ImGui::GetWindowDrawList()->AddRect(ImGui::GetWindowPos(), ImVec2(ImGui::GetWindowPos().x + stripW, ImGui::GetWindowPos().y + ImGui::GetWindowHeight()), col(0.95f, 0.95f, 0.98f, 0.6f));
    if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(0) && track) selTrack_ = tid;
    // inserts and sends live in a fixed-height area so every fader lines up
    ImGui::BeginChild("##routing", ImVec2(0, style::px(172.f)), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    ImGui::TextDisabled("Inserts");
    if (track) {
      for (std::size_t i = 0; i < track->inserts.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const auto& in = track->inserts[i];
        const bool offline = !in.instance;
        if (offline) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.9f, 0.5f, 0.3f, 1.f));
        if (ImGui::Selectable(in.descriptor.name.c_str(), false, 0, ImVec2(stripW - style::px(36.f), 0))) {
          if (dynamic_cast<instruments::Sampler*>(in.instance)) { selTrack_ = tid; showSampler_ = true; }
        }
        if (offline) ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) { const bool was = deviceRunning_; if (was) device_->stop(); session_->removeInsert(tid, i); if (was) { std::string e; device_->start(&e); } ImGui::PopID(); break; }
        ImGui::PopID();
      }
      if (ImGui::SmallButton("+ Sampler")) {
        const bool was = deviceRunning_; if (was) device_->stop();
        session_->addInsert(tid, std::make_unique<instruments::Sampler>(), instruments::Sampler::descriptor(), 0);
        if (was) { std::string e; device_->start(&e); }
        selTrack_ = tid; showSampler_ = true;
      }
    } else ImGui::TextDisabled("-");
    ImGui::Separator();
    // sends
    ImGui::TextDisabled("Sends");
    if (track) {
      for (std::size_t i = 0; i < track->sends.size(); ++i) {
        ImGui::PushID(static_cast<int>(i) + 100);
        auto& s = track->sends[i];
        const session::Bus* b = session_->bus(s.bus);
        ImGui::Text("%s", b ? b->name.c_str() : "?");
        float lv = s.levelDb;
        ImGui::SetNextItemWidth(stripW - style::px(16.f));
        if (ImGui::SliderFloat("##lv", &lv, -60.f, 6.f, "%.0f dB")) session_->setSendLevel(tid, i, lv);
        ImGui::PopID();
      }
      if (!busIds.empty()) {
        if (ImGui::SmallButton("+ Send")) ImGui::OpenPopup("sendmenu");
        if (ImGui::BeginPopup("sendmenu")) {
          for (BusId b : busIds) if (b != session::kMaster && ImGui::MenuItem(session_->bus(b)->name.c_str())) {
            const bool was = deviceRunning_; if (was) device_->stop();
            session_->addSend(tid, b, -6.f, false);
            if (was) { std::string e; device_->start(&e); }
          }
          ImGui::EndPopup();
        }
      }
    }
    ImGui::EndChild();
    // input / output boxes and automation mode
    if (track) {
      ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.57f, 0.62f, 1.f));
      ImGui::TextUnformatted(track->mono ? "In 1" : "In 1-2");
      ImGui::PopStyleColor();
      const session::Bus* ob = session_->bus(track->output);
      ImGui::SetNextItemWidth(stripW - style::px(16.f));
      if (ImGui::BeginCombo("##out", ob && track->output != session::kMaster ? ob->name.c_str() : "Out 1-2")) {
        for (BusId b : busIds) { const std::string n = b == session::kMaster ? "Out 1-2" : session_->bus(b)->name; if (ImGui::Selectable(n.c_str(), b == track->output)) session_->setTrackOutput(tid, b); }
        ImGui::EndCombo();
      }
    }
    if (track && trackPitchSelectionCount(tid) > 0) {   // a count badge: click lists the track's saved Pitch Editor selections
      const std::string lab = "sel " + std::to_string(trackPitchSelectionCount(tid));
      if (style::chip(lab.c_str(), false, 0xFFC8A03C, ImVec2(stripW - style::px(16.f), style::px(20.f)))) ImGui::OpenPopup("##tracksel");
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("Saved Pitch Editor selections on this track");
      if (ImGui::BeginPopup("##tracksel")) { drawPitchSelectionList(tid); ImGui::EndPopup(); }
    }
    {
      const bool au = strip->automationOn();
      if (style::chip(au ? "auto: read" : "auto: off", au, 0xFF3FA84A, ImVec2(stripW - style::px(16.f), style::px(20.f)))) strip->setAutomationOn(!au);
    }
    // pan knob
    {
      float pan = strip->pan();
      ImGui::SetCursorPosX((stripW - style::px(40.f)) * 0.5f);
      if (style::knob("##pan", "pan", &pan, -1.f, 1.f, 0.f, "%+.2f", 0xFFE8B84A, 30.f, true)) strip->setPan(pan);
    }
    // mute / solo / rec
    if (toggle("M", strip->muted(), ImVec4(0.2f, 0.45f, 0.7f, 1.f), ImVec2(style::px(30.f), style::px(22.f)))) { if (track) setMuteGrouped(tid, !strip->muted()); else strip->setMute(!strip->muted()); }
    if (track) {
      ImGui::SameLine();
      if (toggle("S", track->solo, ImVec4(0.8f, 0.7f, 0.1f, 1.f), ImVec2(style::px(30.f), style::px(22.f)))) setSoloGrouped(tid, !track->solo);
      ImGui::SameLine();
      const bool armed = track->source->armed();
      if (toggle("R", armed, ImVec4(0.8f, 0.1f, 0.1f, 1.f), ImVec2(style::px(30.f), style::px(22.f)))) setArmGrouped(tid, !armed);
    }
    // fader + meter
    float db = strip->gainDb();
    const float avail = std::max(120.f, ImGui::GetContentRegionAvail().y - 70.f);
    ImGui::SetCursorPosX(10);
    if (style::fader("##fader", &db, ImVec2(style::px(40.f), avail))) strip->setGainDb(db);
    const ImVec2 fp = ImGui::GetItemRectMin();
    ImGui::SameLine();
    const ImVec2 mp = ImGui::GetCursorScreenPos();
    const float pl = levels_[strip][0], pr = levels_[strip][1];
    if (meterMode() == MeterMode::Peak) {
      style::ledMeter(ImGui::GetWindowDrawList(), ImVec2(mp.x + style::px(2.f), fp.y + 2), ImVec2(style::px(9.f), avail - 4), pl, strip->meter().clipped());
      style::ledMeter(ImGui::GetWindowDrawList(), ImVec2(mp.x + style::px(13.f), fp.y + 2), ImVec2(style::px(9.f), avail - 4), pr, strip->meter().clipped());
    } else {
      const bool vu = meterMode() == MeterMode::Vu;
      const int kType = meterMode() == MeterMode::K20 ? 20 : meterMode() == MeterMode::K14 ? 14 : 12;
      const float lo = vu ? -20.f : -30.f, hi = vu ? 3.f : 12.f;
      for (std::size_t ch = 0; ch < 2; ++ch)
        style::scaleMeter(ImGui::GetWindowDrawList(), ImVec2(mp.x + style::px(2.f) + style::px(11.f) * static_cast<float>(ch), fp.y + 2), ImVec2(style::px(9.f), avail - 4), meterReading(strip, ch),
                          vu ? lo - 1.f : strip->levels().peakK(ch, kType), lo, hi, !vu);
    }
    ImGui::Dummy(ImVec2(style::px(26.f), avail));
    if (ImGui::IsItemClicked()) strip->meter().resetClip();
    if (meterMode() == MeterMode::Peak) ImGui::TextDisabled("%.1f dB", static_cast<double>(db));
    else ImGui::TextDisabled("%.1f dB  %+.1f", static_cast<double>(db), static_cast<double>(std::max(meterReading(strip, 0), meterReading(strip, 1))));
    // name
    if (track) {
      ImGui::SetNextItemWidth(stripW - style::px(16.f));
      ImGui::PushStyleColor(ImGuiCol_FrameBg, style::shade(sc, 0.55f, 255));
      ImGui::InputText("##nm", &track->name);
      ImGui::PopStyleColor();
    } else ImGui::TextUnformatted(title);
    ImGui::EndChild();
    ImGui::PopID();
    ImGui::SameLine();
  };
  for (TrackId id : ids) { session::Track* t = session_->track(id); drawStrip(t->name.c_str(), t->strip, t, id, 0, false); }
  for (BusId b : busIds) {
    if (b == session::kMaster) continue;
    session::Bus* bus = session_->bus(b);
    drawStrip(bus->name.c_str(), bus->strip, nullptr, -1, b, false);
  }
  if (session::Bus* m = session_->bus(session::kMaster)) drawStrip("Master", m->strip, nullptr, -1, session::kMaster, true);
  ImGui::SameLine();
  ImGui::BeginGroup();
  if (ImGui::Button("+ Aux bus")) {
    const bool was = deviceRunning_; if (was) device_->stop();
    session_->addBus("Aux " + std::to_string(busIds.size()));
    if (was) { std::string e; device_->start(&e); }
  }
  ImGui::EndGroup();
  ImGui::EndChild();
}

}  // namespace wezt::ui
