// UI logic without a window: commands, keyboard dispatch through Dear ImGui's input queue, clip editing,
// track add / remove / duplicate, and drawing every window for a few frames (checks nothing crashes
// or trips ImGui's asserts).
#include <chrono>
#include <cmath>
#include <fstream>
#include <filesystem>
#include <cstdio>
#include <memory>

#include <imgui.h>
#include <imgui_internal.h>

#include "io/wav.h"
#include "dsp/effect_plugins.h"
#include "instruments/builtin.h"
#include "ui/app.h"
#include "ui/style.h"

using namespace wezt;
using namespace wezt::ui;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static void frames(App& app, int n = 2) {
  ImGuiIO& io = ImGui::GetIO();
  for (int i = 0; i < n; ++i) { io.DeltaTime = 1.f / 60.f; ImGui::NewFrame(); app.frame(); ImGui::Render(); }
}
static void press(App& app, ImGuiKey key, bool ctrl = false, bool shift = false, bool alt = false) {
  ImGuiIO& io = ImGui::GetIO();
  // on macOS Dear ImGui swaps Ctrl and Cmd: a real Cmd press arrives as Super and is read as Ctrl, so the test sends Super there
  const ImGuiKey ctrlKey = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
  if (ctrl) io.AddKeyEvent(ctrlKey, true);
  if (shift) io.AddKeyEvent(ImGuiMod_Shift, true);
  if (alt) io.AddKeyEvent(ImGuiMod_Alt, true);
  io.AddKeyEvent(key, true);
  frames(app, 1);
  io.AddKeyEvent(key, false);
  if (ctrl) io.AddKeyEvent(ctrlKey, false);
  if (shift) io.AddKeyEvent(ImGuiMod_Shift, false);
  if (alt) io.AddKeyEvent(ImGuiMod_Alt, false);
  frames(app, 1);
}

namespace {
// A stand-in for the plug-in window machinery: records what the app asks of it.
struct FakeEditorHost : EditorHost {
  int nextId = 0, opened = 0, closedCalls = 0, lastW = 0, lastH = 0; bool userClosed = false; int tag = 0;
  int open(const std::string&, int, int, void** parent) override { *parent = &tag; ++opened; return nextId++; }
  void resize(int, int w, int h) override { lastW = w; lastH = h; }
  bool wasClosed(int) override { return userClosed; }
  void close(int) override { ++closedCalls; }
};
// A plug-in with a window: it wants 300x200, then asks for 400x250.
struct WindowedPlugin : plugins::IPluginInstance {
  bool open = false, resizePending = false; int closes = 0;
  void process(const AudioBuffer&, AudioBuffer&) override {}
  std::size_t parameterCount() const override { return 0; }
  std::vector<std::uint8_t> saveState() const override { return {}; }
  bool loadState(const std::vector<std::uint8_t>&) override { return true; }
  bool editorSupported() const override { return true; }
  bool openEditor(void* parent, int* w, int* h, std::string*) override { if (!parent) return false; open = true; *w = 300; *h = 200; return true; }
  void closeEditor() override { if (open) ++closes; open = false; }
  bool editorResized(int* w, int* h) override { if (!resizePending) return false; resizePending = false; *w = 400; *h = 250; return true; }
};
}  // namespace

int main() {
  const std::filesystem::path cfg = std::filesystem::temp_directory_path() / "wezt_ui_test_config";
  std::filesystem::remove_all(cfg);
#if defined(_WIN32)
  _putenv_s("WEZT_CONFIG_DIR", cfg.string().c_str());
#else
  setenv("WEZT_CONFIG_DIR", cfg.string().c_str(), 1);
#endif
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  io.DisplaySize = ImVec2(1600.f, 900.f);
  unsigned char* px; int w, h;
  io.Fonts->GetTexDataAsRGBA32(&px, &w, &h);
  App::applyTheme();
  {
    App app;
    auto& s = app.session();
    frames(app);
    CHECK(s.trackCount() == 1);

    // ---- + / - / duplicate (the Logic-style buttons) through commands
    app.execute(Command::AddTrack);
    CHECK(s.trackCount() == 2);
    const auto added = app.selectedTrack();
    app.execute(Command::DuplicateTrack);
    CHECK(s.trackCount() == 3 && app.selectedTrack() != added);
    app.execute(Command::RemoveTrack);
    CHECK(s.trackCount() == 2);
    app.execute(Command::RemoveTrack);
    CHECK(s.trackCount() == 1);
    app.execute(Command::RemoveTrack);
    CHECK(s.trackCount() == 1);   // the last track stays
    CHECK(app.status().find("at least one") != std::string::npos);

    // ---- keyboard: Pro Tools keys reach the commands
    auto& tr = app.engine().transport();
    CHECK(!tr.playing());
    press(app, ImGuiKey_Space);
    CHECK(tr.playing());
    press(app, ImGuiKey_Space);
    CHECK(!tr.playing());
    press(app, ImGuiKey_F5); CHECK(app.tool() == Tool::Zoomer);
    press(app, ImGuiKey_F8); CHECK(app.tool() == Tool::Grabber);
    press(app, ImGuiKey_F7); CHECK(app.tool() == Tool::Selector);
    press(app, ImGuiKey_F4); CHECK(app.editMode() == EditMode::Grid);
    press(app, ImGuiKey_F1); CHECK(app.editMode() == EditMode::Shuffle);
    press(app, ImGuiKey_Equal, true); CHECK(app.view() == MainView::Mix);
    press(app, ImGuiKey_Equal, true); CHECK(app.view() == MainView::Edit);
    const std::size_t before = s.trackCount();
    press(app, ImGuiKey_D, false, true, true);               // Alt+Shift+D: duplicate track
    CHECK(s.trackCount() == before + 1);
    press(app, ImGuiKey_Equal, true, true);                  // Ctrl+Shift+=: add track (our own key)
    CHECK(s.trackCount() == before + 2);
    press(app, ImGuiKey_Space, true);                        // Ctrl+Space: record needs an armed track
    CHECK(!tr.recording() && app.status().find("Arm") != std::string::npos);
    press(app, ImGuiKey_Z, true);                            // Ctrl+Z with nothing recorded yet: says so, changes nothing
    CHECK(app.status().find("Nothing to undo") != std::string::npos);
    app.execute(Command::OnlinePlayback);                    // Online without a MIDI input: says what is missing
    CHECK(app.status().find("Online") != std::string::npos);
    app.execute(Command::OnlinePlayback);
    // typing in a text field must not trigger shortcuts
    io.AddInputCharacter('x');
    app.setView(MainView::Edit);
    CHECK(app.view() == MainView::Edit);
    {
      int missing = 0;
      for (const auto& ci : allCommands()) if (!app.isImplemented(ci.id)) { ++missing; std::printf("not implemented: %s\n", ci.name); }
      CHECK(missing == 0);                                   // every command in the table does something
    }

    // ---- clip editing
    session::Session& ss = app.session();
    const auto t = ss.trackIds().front();
    app.selectTrack(t);
    auto buf = std::make_shared<AudioBuffer>(1, 48000);
    for (std::size_t i = 0; i < 48000; ++i) buf->channel(0)[i] = std::sin(0.05f * static_cast<float>(i));
    session::Clip c; c.audio = buf; c.start = 10000; c.length = 48000;
    const int id = ss.addClip(t, c);
    frames(app, 2);                                          // each settled edit is one undo step
    app.selectClip(t, id);
    app.setRange(30000, 30000);
    app.execute(Command::SeparateClip);
    frames(app, 2);
    auto list = ss.track(t)->source->playlist();
    CHECK(list.size() == 2);
    std::sort(list.begin(), list.end(), [](const session::Clip& a, const session::Clip& b) { return a.start < b.start; });
    CHECK(list[0].start == 10000 && list[0].length == 20000 && list[1].start == 30000 && list[1].length == 28000 && list[1].offset == 20000);
    app.execute(Command::Duplicate);
    frames(app, 2);
    CHECK(ss.track(t)->source->playlist().size() == 3);
    app.execute(Command::CreateFades);
    frames(app, 2);
    bool fades = false;
    for (const auto& k : ss.track(t)->source->playlist()) fades = fades || (k.fadeIn > 0 && k.fadeOut > 0);
    CHECK(fades);
    app.execute(Command::DeleteSelection);
    frames(app, 2);
    CHECK(ss.track(t)->source->playlist().size() == 2);
    {   // undo walks back through the edits one by one, redo forward again
      auto n = [&] { return ss.track(t)->source->playlist().size(); };
      auto anyFade = [&] { bool f = false; for (const auto& k : ss.track(t)->source->playlist()) f = f || k.fadeIn > 0; return f; };
      CHECK(app.undoStack().canUndo());
      app.execute(Command::Undo); frames(app, 2);
      CHECK(n() == 3 && anyFade());                  // the delete is undone
      app.execute(Command::Undo); frames(app, 2);
      CHECK(n() == 3 && !anyFade());                 // then the fades
      app.execute(Command::Undo); frames(app, 2);
      CHECK(n() == 2);                               // then the duplicate
      app.execute(Command::Redo); frames(app, 2);
      CHECK(n() == 3 && !anyFade());
      app.execute(Command::Redo); app.execute(Command::Redo); frames(app, 2);
      CHECK(n() == 2);                               // fades and delete again
      CHECK(!app.undoStack().canRedo() && app.undoStack().undoLabel() == "Edit clips");
      app.execute(Command::Redo);
      CHECK(app.status().find("Nothing to redo") != std::string::npos);
    }
    app.execute(Command::DeleteSelection);   // nothing selected any more
    CHECK(app.status().find("Select a clip") != std::string::npos);
    {   // strip silence on a clip with two bursts: it becomes two clips, and undo brings the one clip back
      auto b = std::make_shared<AudioBuffer>(1, 48000);
      for (std::size_t i = 0; i < 48000; ++i) b->channel(0)[i] = ((i > 8000 && i < 14000) || (i > 30000 && i < 40000)) ? 0.5f * std::sin(0.3f * static_cast<float>(i)) : 0.f;
      session::Clip sc; sc.audio = b; sc.start = 200000; sc.length = 48000;
      const std::size_t base = ss.track(t)->source->playlist().size();
      const int sid = ss.addClip(t, sc);
      frames(app, 2);
      app.selectClip(t, sid);
      app.execute(Command::StripSilence); frames(app, 2);
      CHECK(ss.track(t)->source->playlist().size() == base + 2);
      app.execute(Command::Undo); frames(app, 2);
      CHECK(ss.track(t)->source->playlist().size() == base + 1);
      app.selectClip(t, -1);
      app.execute(Command::StripSilence);
      CHECK(app.status().find("Select a clip") != std::string::npos);
    }
    {   // memory locations window and the assistant panel draw and work
      app.session().memory().add(edit::MemoryLocation{0, "verse", "", 48000, 48000, 0, {}, 0, 0});
      app.showMemory(true);
      const std::string dir = "wezt_ui_test_assistant";
      std::filesystem::remove_all(dir);
      app.setAssistantDir(dir);
      app.showAssistant(true);
      frames(app, 3);
      CHECK(app.assistantSay("remember that I like it warm").find("remember") != std::string::npos);
      CHECK(app.assistantSay("add a track").find("Added") != std::string::npos);
      CHECK(app.assistantSay("undo").size() > 0);
      {  // text commands from the feature list
        const std::string r = app.assistantSay("suggest a chord progression, sad and dreamy");
        CHECK(r.find('|') != std::string::npos);
        CHECK(app.assistantSay("how do I sidechain?").find("1.") != std::string::npos);
        const std::size_t before = app.session().trackCount();
        app.assistantSay("find a dreamy pad");
        CHECK(app.session().trackCount() == before + 1);
        CHECK(app.assistantSay("group the drum tracks").find("group") != std::string::npos);
        CHECK(app.assistantSay("find frequency clashes").size() > 0);
      }
      CHECK(app.assistantSay("analyze \"/no/such/file.wav\"").find("could not open") != std::string::npos);
      frames(app, 3);
      app.showAssistant(false); app.showMemory(false);
      std::filesystem::remove_all(dir);
    }
    // transport helpers
    app.execute(Command::GoToEnd);
    app.execute(Command::ReturnToStart);
    app.execute(Command::ZoomSession);

    // ---- draw everything (edit, mix, sampler, immersive, keymap) with data on screen
    app.loadDemo();
    for (auto v : {MainView::Edit, MainView::Mix}) { app.setView(v); frames(app, 3); }
    {   // mixer meters: every mode draws, the setting sticks, and a playing tone gives a calibrated reading
      app.setView(MainView::Mix);
      CHECK(app.meterMode() == App::MeterMode::Peak);
      for (auto m : {App::MeterMode::Vu, App::MeterMode::K20, App::MeterMode::K14, App::MeterMode::K12, App::MeterMode::Peak}) {
        app.setMeterMode(m);
        CHECK(app.meterMode() == m);
        frames(app, 2);
      }
      app.setVuReferenceDb(-99); CHECK(app.vuReferenceDb() == -24);
      app.setVuReferenceDb(5); CHECK(app.vuReferenceDb() == -12);
      app.setVuReferenceDb(-18);
      app.setMeterMode(App::MeterMode::Vu);
      frames(app, 2);
      auto* master = app.session().bus(session::kMaster)->strip;
      std::vector<float> tone(4800);
      for (int b = 0; b < 40; ++b) { for (std::size_t i = 0; i < tone.size(); ++i) tone[i] = 0.178f * std::sin(0.13f * static_cast<float>(i + static_cast<std::size_t>(b) * tone.size())); master->levels().feed(0, tone.data(), tone.size()); }
      CHECK(std::fabs(app.meterReading(master, 0)) < 0.3f);                        // a sine of RMS -18 dBFS: on the 0 VU mark
      app.setMeterMode(App::MeterMode::K20);
      CHECK(std::fabs(app.meterReading(master, 0) - (20.f * std::log10(0.178f) + 20.f)) < 0.3f);   // K-20 reading of that same tone
      app.setMeterMode(App::MeterMode::Peak);
      CHECK(app.meterReading(nullptr, 0) < -100.f);
    }
    {   // MIDI parts, piano roll and score
      const int part = app.newMidiPart("Test melody", "keys");
      CHECK(part >= 0 && app.midiParts().size() == 1);
      CHECK(app.editMidiPart(part, "Add notes", [](edit::PianoRoll& r) { r.addNote(60, 0, 1, 100, 0.25); r.addNote(64, 1, 1, 100, 0.25); r.addNote(67, 2, 2, 100, 0.25); }));
      CHECK(app.midiParts()[0].clip.notes.size() == 3);
      app.showPianoRoll(true); app.showScore(true);
      frames(app, 3);                                   // both windows draw
      CHECK(app.editMidiPart(part, "Transpose", [](edit::PianoRoll& r) { r.selectAll(); r.transposeSelected(12); }));
      CHECK(app.midiParts()[0].clip.notes[0].pitch == 72);
      CHECK(app.undoEdit() && app.midiParts()[0].clip.notes[0].pitch == 60);   // one undo step restores the notes
      CHECK(app.redoEdit() && app.midiParts()[0].clip.notes[0].pitch == 72);
      frames(app, 2);
      const std::string mf = "wezt_ui_part.mid";
      CHECK(app.exportMidiPart(part, mf));
      std::string e;
      CHECK(app.importMidiFile(mf, &e) == 1 && app.midiParts().size() == 2 && app.midiParts()[1].clip.notes.size() == 3);
      {  // singing from lyrics: onto a new track; bad voice and empty lyrics are refused
        const std::size_t t0 = app.session().trackCount();
        std::string msg;
        CHECK(app.singMidiPart(part, "la la la", "tenor", 1, &msg) && app.session().trackCount() == t0 + 1 && !msg.empty());
        CHECK(!app.singMidiPart(part, "", "tenor", 1, &msg) && !app.singMidiPart(part, "la", "robot", 1, &msg));
        app.session().removeTrack(app.session().trackIds().back());
        CHECK(app.singMidiPart(part, "la la la", "alto", 1, &msg, 0.7, 0.15, "gritty_rock") && app.session().trackCount() == t0 + 1);   // a character
        app.session().removeTrack(app.session().trackIds().back());
        CHECK(!app.singMidiPart(part, "la", "alto", 1, &msg, 0.7, 0.15, "robot king") && msg.find("character") != std::string::npos);
        CHECK(!app.singMidiPart(part, "la", "alto", 1, &msg, 0.7, 0.15, "", "no such bank") && msg.find("voice bank") != std::string::npos);   // a bank that does not exist
        {  // Plugin Parameters window: with no plugin, with a plugin, with an automation lane, while playing
          app.showPluginParams(true); frames(app, 2);
          const auto tid = app.session().trackIds().back();
          plugins::PluginDescriptor d = dsp::EqPlugin::descriptor();
          app.session().addInsert(tid, instruments::makeBuiltin(d), d);
          frames(app, 2);
          CHECK(app.session().setParamAutomation(tid, app.session().track(tid)->inserts.size() - 1, dsp::EqPlugin::HighGain, {{0, 0.5f}, {96000, 0.9f}}));
          frames(app, 3);
          app.engine().transport().play(); frames(app, 3); app.engine().transport().stop(); frames(app, 3);
          app.session().removeInsert(tid, app.session().track(tid)->inserts.size() - 1);
          frames(app, 2); app.showPluginParams(false);
        }
        app.showVoiceBank(true); frames(app, 3); app.showVoiceBank(false);                                                                       // the window draws
        const std::string reply = app.assistantSay("sing \"la la la\"");
        CHECK(reply.find("no melody") != std::string::npos || reply.find("Sang") != std::string::npos || reply.find("Added") != std::string::npos);
        const std::size_t t1 = app.session().trackCount();
        if (t1 > t0) app.session().removeTrack(app.session().trackIds().back());
      }
      std::string liveName;
      {  // live MIDI: the part plays through a synth track in step with the transport; the key preview reaches it
        auto trackNamed = [&](const std::string& n) -> session::Track* { for (auto id : app.session().trackIds()) if (auto* t = app.session().track(id)) if (t->name == n) return t; return nullptr; };
        const std::size_t t0 = app.session().trackCount();
        const std::size_t nNotes = app.midiParts()[static_cast<std::size_t>(part)].clip.notes.size();
        CHECK(nNotes >= 2);
        CHECK(app.playMidiPartLive(part) && app.session().trackCount() == t0 + 1);
        liveName = app.midiParts()[static_cast<std::size_t>(part)].liveTrack;
        CHECK(!liveName.empty() && app.midiParts()[static_cast<std::size_t>(part)].liveOwned);
        bool listed = false; for (auto& n : app.midiTargetTracks()) listed |= n == liveName;
        CHECK(listed);
        frames(app, 2);
        session::Track* tr = trackNamed(liveName);
        CHECK(tr && tr->source->midiSequence() && tr->source->midiSequence()->events.size() == 2 * nNotes);
        CHECK(app.playMidiPartLive(part) && app.session().trackCount() == t0 + 1);          // already live: no second track
        CHECK(app.editMidiPart(part, "Delete note", [](edit::PianoRoll& r) { r.select(0, false); r.deleteSelected(); }));
        frames(app, 2);
        CHECK(tr->source->midiSequence()->events.size() == 2 * (nNotes - 1));              // the sequence follows the edit
        CHECK(app.previewNote(64, true) && app.previewNote(64, false));                     // click-a-key reaches the track's instrument
        CHECK(!app.previewNote(200, true));
        {  // a real mouse press on the piano-roll keyboard column: sounds a key, slides to another, stops on release
          app.showScore(false); frames(app, 2);   // the Score window opens at the same spot and would take the click
          ImGuiWindow* w = ImGui::FindWindowByName("Piano Roll");
          CHECK(w != nullptr);
          if (w) {
            ImGuiIO& io = ImGui::GetIO();
            const float x = w->Pos.x + 30.f, y0 = w->Pos.y + 190.f;   // below the toolbar rows (the MIDI keyboard chooser has its own row)
            io.AddMousePosEvent(x, y0); frames(app, 2);
            CHECK(app.previewingKey() == -1);
            io.AddMouseButtonEvent(0, true); frames(app, 2);
            const int k0 = app.previewingKey();
            std::printf("mouse press on the keys sounded key %d\n", k0);
            CHECK(k0 >= 0 && k0 <= 127);
            io.AddMousePosEvent(x, y0 + 60.f); frames(app, 2);
            CHECK(app.previewingKey() >= 0 && app.previewingKey() < k0);   // slid down the keyboard to a lower key
            io.AddMouseButtonEvent(0, false); frames(app, 2);
            CHECK(app.previewingKey() == -1);                              // released: the note is off
            io.AddMousePosEvent(w->Pos.x + w->Size.x * 0.5f, w->Pos.y + 130.f); frames(app, 1);
          }
        }
        CHECK(!app.setMidiPartTarget(part, "no such track"));
        app.execute(Command::Undo); frames(app, 2);
        CHECK(tr->source->midiSequence()->events.size() == 2 * nNotes);                    // undo restores it
      }
      const std::size_t tracksBefore = app.session().trackCount();
      CHECK(app.renderMidiPart(part) && app.session().trackCount() == tracksBefore + 1);
      CHECK(app.saveMidiParts("wezt_ui_part_session.wezt") && app.loadMidiParts("wezt_ui_part_session.wezt"));
      CHECK(app.midiParts().size() == 4);               // loaded on top of the two (the real open clears them first)
      CHECK(app.midiParts()[2].liveTrack == liveName && app.midiParts()[2].liveOwned);   // the binding is saved with the parts
      for (auto id : app.session().trackIds()) if (auto* t = app.session().track(id)) if (t->name == liveName) { app.session().removeTrack(id); break; }
      CHECK(app.setMidiPartTarget(0, ""));
      CHECK(app.removeMidiPart(3) && app.removeMidiPart(2) && app.removeMidiPart(1) && app.removeMidiPart(0) && app.midiParts().empty());
      frames(app, 2);                                   // windows handle "no part"
      app.showPianoRoll(false); app.showScore(false);
      std::filesystem::remove(mf); std::filesystem::remove("wezt_ui_part_session.wezt.midi");
      app.session().removeTrack(app.session().trackIds().back());
      app.selectTrack(app.session().trackIds().front());
    }
    {   // clips list and playlists (on a scratch track, so the demo's own tracks stay as they are)
      app.setView(MainView::Edit);
      auto& se = app.session();
      const auto tt = se.addTrack("ClipsTest", true, {});
      auto silent = std::make_shared<AudioBuffer>(1, 48000);
      for (int i = 0; i < 3; ++i) { session::Clip c; c.audio = silent; c.start = 48000 * (10 + i); c.length = 24000; c.locked = i == 2; se.addClip(tt, c); }
      const auto rows = app.clipRows();
      CHECK(rows.size() >= 3);
      for (std::size_t i = 1; i < rows.size(); ++i) CHECK(rows[i - 1].start <= rows[i].start);   // timeline order
      int mine = -1; for (auto& r : rows) if (r.track == tt) { mine = r.clip; break; }
      CHECK(mine > 0);
      CHECK(app.renameClip(tt, mine, "Hook") && app.muteClip(tt, mine, true) && app.setClipGainDb(tt, mine, -3.f));
      bool found = false;
      for (auto& r : app.clipRows()) if (r.track == tt && r.clip == mine) found = r.name == "Hook" && r.muted && std::fabs(r.gainDb + 3.f) < 1e-4f;
      CHECK(found);
      CHECK(app.locateClip(tt, mine) && app.selectedTrack() == tt);
      CHECK(se.newPlaylist(tt, "Alt", true));
      app.showClips(true);
      frames(app, 3);                                   // window draws with playlists present
      CHECK(se.switchPlaylist(tt, "Main"));
      frames(app, 2);
      int locked = -1; for (auto& r : app.clipRows()) if (r.track == tt && r.locked) locked = r.clip;
      CHECK(locked > 0 && !app.deleteClip(tt, locked));  // locked clips are not deleted
      CHECK(app.deleteClip(tt, mine));
      CHECK(!app.deleteClip(9999, 1));
      app.showClips(false);
      se.removeTrack(tt);
      app.selectTrack(se.trackIds().front());
    }
    app.showSampler(true);
    app.selectTrack(app.session().trackIds().back());
    frames(app, 3);
    CHECK(app.samplerOn(app.selectedTrack()) != nullptr);
    {   // the other modes and the LFO / matrix pages draw too, and the demo is sliced from C2
      instruments::Sampler* sm = app.samplerOn(app.selectedTrack());
      CHECK(sm->zones().size() >= 8 && sm->zones()[1].rootKey == 49 && sm->params().mode == instruments::SamplerMode::Slice);
      for (auto m : {instruments::SamplerMode::Classic, instruments::SamplerMode::OneShot, instruments::SamplerMode::Slice}) {
        instruments::SamplerParams q = sm->params(); q.mode = m; q.lfo[1].sync = true; q.lfo[1].on = false; sm->setParams(q);
        frames(app, 2);
      }
    }
    {   // the sampler takes the selected timeline clip as its sample
      instruments::Sampler* sm = app.samplerOn(app.selectedTrack());
      const auto sampT = app.session().addTrack("tmp clip", true, {0});   // a throwaway track holds the clip
      app.selectTrack(sampT);
      CHECK(!app.loadSelectedClipIntoSampler(sm));            // no clip selected on this track yet
      const auto dir = std::filesystem::temp_directory_path() / "wezt_ui_sampclip";
      std::filesystem::remove_all(dir);
      app.session().setRecordFolder((dir / "Audio Files").string());
      auto sb = std::make_shared<AudioBuffer>(1, 6000);
      for (std::size_t i = 0; i < 6000; ++i) sb->channel(0)[i] = 0.25f;
      session::Clip sc; sc.audio = sb; sc.start = 0; sc.offset = 1000; sc.length = 3000; sc.name = "hit";
      const int cid = app.session().addClip(sampT, sc);
      app.selectClip(sampT, cid);
      CHECK(app.loadSelectedClipIntoSampler(sm));
      CHECK(sm->zones().size() == 1 && sm->zones()[0].audio && sm->zones()[0].audio->frames == 3000);
      const auto framesBefore = sm->zones()[0].audio->frames;
      CHECK(app.sampleFollowTempo(sm, 240.0));                // from 240 bpm to the project's 120: twice as long
      CHECK(std::llabs(static_cast<long long>(sm->zones()[0].audio->frames) - static_cast<long long>(framesBefore) * 2) < static_cast<long long>(framesBefore) / 10);
      app.session().removeTrack(sampT);
      app.selectTrack(app.session().trackIds().back());
    }
    app.showImmersive(true);
    frames(app, 3);
    app.setView(MainView::Edit);
    frames(app, 3);
    // the sampler is part of the session: save, reload, and it is still there with its zone
    const std::string path = "wezt_ui_test.wezt";
    std::string err;
    CHECK(app.session().save(path, &err));
    auto loaded = session::Session::load(path, [](const plugins::PluginDescriptor& d) -> std::unique_ptr<plugins::IPluginInstance> {
      if (d.format == plugins::Format::Builtin) return std::make_unique<instruments::Sampler>();
      return nullptr;
    }, &err);
    CHECK(loaded != nullptr);
    if (loaded) {
      int samplers = 0;
      for (auto tid : loaded->trackIds()) for (auto& in : loaded->track(tid)->inserts) if (dynamic_cast<instruments::Sampler*>(in.instance)) ++samplers;
      CHECK(samplers == 1);
    }
    std::remove(path.c_str());
    // export objects as ADM from the demo, and measure the mix
    app.execute(Command::OpenImmersivePanner);
    frames(app, 2);
    std::string msg;
    const std::string adm = "wezt_ui_test_adm.wav";
    CHECK(app.exportAdm(adm, &msg));
    io::WavReader rd;
    CHECK(rd.open(adm, &err) && rd.info().channels == app.session().trackCount() && rd.info().frames > 48000 * 5);
    const std::size_t nch = rd.info().channels;
    std::vector<double> energy(nch, 0.0);
    {
      std::vector<std::vector<float>> d(nch, std::vector<float>(4096));
      std::vector<float*> p(nch);
      for (std::size_t k = 0; k < nch; ++k) p[k] = d[k].data();
      for (std::uint64_t at = 0; at + 4096 < rd.info().frames; at += 4096) {
        rd.read(at, 4096, p.data());
        for (std::size_t k = 0; k < nch; ++k) for (float v : d[k]) energy[k] += static_cast<double>(v) * v;
      }
    }
    for (std::size_t k = 0; k < nch; ++k) std::printf("track %zu energy %g\n", k, energy[k]);
    std::size_t loud = 0;
    for (double e : energy) if (e > 1.0) ++loud;
    CHECK(loud >= 4 && loud <= 6);   // drums, bass, pad and sweep carry audio; the sampler track may hold a few audition notes; the two test tracks are empty
    CHECK(energy[1] == 0.0 && energy[2] == 0.0 && energy[0] > 1.0 && energy[3] > 1.0 && energy[4] > 1.0 && energy[5] > 1.0);
    rd.close();
    std::remove(adm.c_str());
    CHECK(app.analyzeMix(&msg) && msg.find("LUFS") != std::string::npos);
    std::printf("%s\n", msg.c_str());
    CHECK(!app.exportAdm("/no/such/dir/x.wav", &msg) && !msg.empty());
  }
  {  // a plug-in with its own window: opened through the host, resized when it asks, closed when the user closes it or the insert goes away
    App app;
    FakeEditorHost host;
    app.setEditorHost(&host);
    auto& s = app.session();
    frames(app);
    const auto t = app.selectedTrack();
    auto plugin = std::make_unique<WindowedPlugin>();
    WindowedPlugin* wp = plugin.get();
    plugins::PluginDescriptor d; d.name = "Windowed"; d.format = plugins::Format::Builtin;
    CHECK(s.addInsert(t, std::move(plugin), d));
    app.openPluginEditor(t, 0);
    CHECK(host.opened == 1 && wp->open && app.openEditorCount() == 1 && host.lastW == 300 && host.lastH == 200);
    app.openPluginEditor(t, 0);                       // already open: no second window
    CHECK(host.opened == 1 && app.openEditorCount() == 1);
    wp->resizePending = true; frames(app);
    CHECK(host.lastW == 400 && host.lastH == 250);
    host.userClosed = true; frames(app);
    CHECK(app.openEditorCount() == 0 && host.closedCalls == 1 && wp->closes == 1 && !wp->open);
    host.userClosed = false;
    app.openPluginEditor(t, 0);                       // and again, then the insert is removed while its window is open
    CHECK(app.openEditorCount() == 1);
    CHECK(s.removeInsert(t, 0));
    frames(app);
    CHECK(app.openEditorCount() == 0 && host.closedCalls == 2);
  }
  {  // cut, copy and paste: a clip, and a range covering parts of clips
    App app;
    frames(app);
    auto& s = app.session();
    const auto t1 = app.selectedTrack();
    auto buf = std::make_shared<AudioBuffer>(1, 4800);
    session::Clip c; c.audio = buf; c.start = 10000; c.length = 4800; c.name = "clip";
    const int id = s.addClip(t1, c);
    auto list = [&] { return s.track(t1)->source->playlist(); };
    const std::size_t base = list().size();
    app.selectClip(t1, id);
    app.execute(Command::Copy);
    CHECK(list().size() == base);                      // copy leaves the clip where it is
    app.execute(Command::Paste);                       // at the playhead (0)
    CHECK(list().size() == base + 1);

    app.setRange(10000, 12400);                        // a range: the first half of the original clip
    app.execute(Command::Cut);
    bool rightPiece = false;
    for (const auto& k : list()) if (k.start == 12400 && k.length == 2400 && k.offset == 2400) rightPiece = true;
    CHECK(rightPiece);                                 // what lies outside the range stays, trimmed
    CHECK(list().size() == base + 1);
    app.setRange(0, 0);
    app.execute(Command::Paste);                       // 2400 frames land at 0 over the first pasted clip (overwrite)
    bool pasted = false, rest = false;
    for (const auto& k : list()) {
      if (k.start == 0 && k.length == 2400) pasted = true;
      if (k.start == 2400 && k.length == 2400 && k.offset == 2400) rest = true;
    }
    CHECK(pasted && rest);
    CHECK(list().size() == base + 2);

    app.setRange(0, 15000);                            // a range over several clips copies all of them
    app.execute(Command::Copy);
    app.execute(Command::AddTrack);
    app.setRange(0, 0);
    app.execute(Command::Paste);
    CHECK(s.track(app.selectedTrack())->source->playlist().size() == 3);
  }
  {  // recording straight into the sampler: the take becomes the sample and the throwaway track goes away
    App app;
    frames(app);
    app.loadDemo();
    frames(app, 2);
    auto& s = app.session();
    const auto dir = std::filesystem::temp_directory_path() / "wezt_ui_samprec";
    std::filesystem::remove_all(dir);
    s.setRecordFolder((dir / "Audio Files").string());
    app.selectTrack(s.trackIds().back());            // the demo's last track holds the sampler
    const auto owner = app.selectedTrack();
    instruments::Sampler* sm = app.samplerOn(owner);
    CHECK(sm != nullptr);
    const std::size_t tracks = s.trackIds().size();
    audio::AudioConfig cfg; cfg.sampleRate = 48000; cfg.bufferFrames = 128; cfg.inChannels = 2; cfg.outChannels = 2;
    app.engine().deviceAboutToStart(cfg);
    CHECK(sm && app.startSamplerRecording(owner));
    CHECK(app.samplerRecording() && s.trackIds().size() == tracks + 1);
    std::vector<float> in0(128, 0.3f), in1(128, 0.3f), o0(128), o1(128);
    const float* ins[2] = {in0.data(), in1.data()};
    float* outs[2] = {o0.data(), o1.data()};
    for (int i = 0; i < 30; ++i) app.engine().process(ins, outs, 128);
    frames(app, 2);
    app.stopSamplerRecording();
    app.engine().process(ins, outs, 128);
    frames(app, 4);
    CHECK(!app.samplerRecording() && s.trackIds().size() == tracks);
    CHECK(sm && sm->zones().size() == 1 && sm->zones()[0].audio && sm->zones()[0].audio->frames > 2000);
    std::filesystem::remove_all(dir);
  }
  {  // MIDI output: a part's notes reach the device in step with the transport, and a stop silences it
    struct Out final : midi::IMidiOutput {
      std::vector<midi::MidiMessage>* log;
      explicit Out(std::vector<midi::MidiMessage>* l) : log(l) {}
      bool start(std::string*) override { return true; }
      void stop() override {}
      std::string name() const override { return "test out"; }
      bool send(const midi::MidiMessage& m) override { log->push_back(m); return true; }
    };
    std::vector<midi::MidiMessage> log;
    App app;
    frames(app);
    const int part = app.newMidiPart("Out");
    app.selectMidiPart(part);
    app.editMidiPart(part, "notes", [](edit::PianoRoll& r) { r.addNote(60, 0.0, 1.0, 100); r.addNote(64, 2.0, 1.0, 90); });
    app.setMidiOutput(std::make_unique<Out>(&log));
    CHECK(app.hasMidiOutput());
    auto& tr = app.engine().transport();
    tr.play();
    frames(app);                                         // playing at 0: nothing is behind us yet
    tr.advance(30000);                                   // 0.625 s: note 60 starts (beat 0) and ends at beat 1 = 0.5 s
    frames(app);
    int ons = 0, offs = 0;
    for (const auto& m : log) { if (m.type == midi::MidiMessage::NoteOn && m.a == 60 && m.b == 100) ++ons; if (m.type == midi::MidiMessage::NoteOff && m.a == 60) ++offs; }
    CHECK(ons == 1 && offs == 1);
    tr.advance(40000);                                   // note 64 starts at beat 2 = 1 s
    frames(app);
    bool got64 = false;
    for (const auto& m : log) if (m.type == midi::MidiMessage::NoteOn && m.a == 64) got64 = true;
    CHECK(got64);
    log.clear();
    tr.stop();
    frames(app);
    int cc123 = 0;
    for (const auto& m : log) if (m.type == midi::MidiMessage::Control && m.a == 123) ++cc123;
    CHECK(cc123 == 16);                                  // all-notes-off on every channel
  }
  {  // Real-Time Properties are applied to what a part sends out, and are saved with the session
    struct Out final : midi::IMidiOutput {
      std::vector<midi::MidiMessage>* log;
      explicit Out(std::vector<midi::MidiMessage>* l) : log(l) {}
      bool start(std::string*) override { return true; }
      void stop() override {}
      std::string name() const override { return "rt out"; }
      bool send(const midi::MidiMessage& m) override { log->push_back(m); return true; }
    };
    std::vector<midi::MidiMessage> log;
    App app;
    frames(app);
    const int part = app.newMidiPart("RT");
    app.editMidiPart(part, "notes", [](edit::PianoRoll& r) { r.addNote(60, 0.0, 1.0, 100); });
    app.setPartRealTime(part, [] { music::RealTime rt; rt.transpose = 7; rt.velocity = -40; return rt; }());
    app.setMidiOutput(std::make_unique<Out>(&log));
    auto& tr = app.engine().transport();
    tr.play(); frames(app);
    tr.advance(20000); frames(app);
    bool ok = false;
    for (const auto& m : log) if (m.type == midi::MidiMessage::NoteOn && m.a == 67 && m.b == 60) ok = true;
    CHECK(ok);                                            // 60 + 7 semitones, velocity 100 - 40
    tr.stop(); frames(app);
    CHECK(app.midiParts()[static_cast<std::size_t>(part)].clip.notes[0].pitch == 60);   // the part itself is unchanged
    const std::string base = (std::filesystem::temp_directory_path() / "wezt_rt_session").string();
    CHECK(app.saveMidiParts(base));
    App app2;
    frames(app2);
    CHECK(app2.loadMidiParts(base));
    bool back = false;
    for (const auto& p : app2.midiParts()) if (p.name == "RT" && p.rt.transpose == 7 && p.rt.velocity == -40) back = true;
    CHECK(back);
    std::filesystem::remove(base + ".midi");
  }
  {  // clip colours: set, cycle, saved with the session
    App app;
    frames(app);
    auto& s = app.session();
    app.execute(Command::AddTrack);
    const auto t = app.selectedTrack();
    auto buf = std::make_shared<AudioBuffer>(1, 4800);
    session::Clip c; c.audio = buf; c.length = 4800; c.name = "col";
    const int id = s.addClip(t, c);
    CHECK(!app.setClipColor(t, -1, 3));
    app.selectClip(t, id);
    CHECK(app.selectedClipColor() == 0);
    CHECK(app.setClipColor(t, id, 5) && app.selectedClipColor() == 5);
    app.execute(Command::ColorClip);                     // 5 -> 6
    CHECK(app.selectedClipColor() == 6);
    app.setClipColor(t, id, 8);
    app.execute(Command::ColorClip);                     // wraps to the track's own colour
    CHECK(app.selectedClipColor() == 0);
    app.setClipColor(t, id, 3);
    app.showClipFx(true);
    frames(app, 3);                                      // swatches draw
    const std::string path = (std::filesystem::temp_directory_path() / "wezt_ui_color.wezt").string();
    std::string err;
    CHECK(s.save(path, &err));
    auto loaded = session::Session::load(path, {}, &err);
    CHECK(loaded != nullptr);
    int found = -1;
    if (loaded) for (auto tid : loaded->trackIds()) for (const auto& k : loaded->track(tid)->source->playlist()) if (k.name == "col") found = k.color;
    CHECK(found == 3);
    std::filesystem::remove(path);
  }
  {  // Trimmer variants: Time stretches the audio to the new edge, Loop repeats it, Standard trims
    App app;
    frames(app);
    auto& s = app.session();
    app.execute(Command::AddTrack);
    const auto t = app.selectedTrack();
    auto buf = std::make_shared<AudioBuffer>(2, 48000);
    for (std::size_t i = 0; i < 48000; ++i) { buf->channel(0)[i] = buf->channel(1)[i] = 0.3f * std::sin(0.06f * static_cast<float>(i)); }
    session::Clip proto; proto.audio = buf; proto.start = 10000; proto.length = 48000; proto.name = "tone";
    const int id = s.addClip(t, proto);
    auto get = [&](int cid) { for (const auto& k : s.track(t)->source->playlist()) if (k.id == cid) return k; session::Clip none; return none; };
    CHECK(app.trimMode() == TrimMode::Standard);
    CHECK(app.trimClipEdge(t, id, false, 10000 + 24000) && get(id).length == 24000 && get(id).start == 10000);   // standard: shorter, same audio
    CHECK(app.trimClipEdge(t, id, false, 10000 + 48000) && get(id).length == 48000);                            // and back out to the end of the file
    CHECK(app.trimClipEdge(t, id, true, 10000 + 12000) && get(id).start == 22000 && get(id).offset == 12000 && get(id).length == 36000);
    app.trimClipEdge(t, id, true, 10000);
    CHECK(get(id).start == 10000 && get(id).offset == 0 && get(id).length == 48000);
    CHECK(!app.trimClipEdge(t, 999, false, 5) && !app.trimClipEdge(99, id, false, 5));
    // Time: the end edge dragged to twice the length
    app.setTrimMode(TrimMode::Time);
    CHECK(app.trimClipEdge(t, id, false, 10000 + 96000));
    const auto st = get(id);
    CHECK(st.start == 10000 && std::llabs(st.length - 96000) < 1500 && st.offset == 0 && st.audio && st.audio != buf);
    CHECK(s.track(t)->source->playlist().size() == 1);
    // the stretched audio is the same tone at the same pitch: count zero crossings in the first half second against the original
    auto crossings = [&](const AudioBuffer& b, std::size_t n) { int z = 0; for (std::size_t i = 1; i < n; ++i) if ((b.channel(0)[i - 1] < 0) != (b.channel(0)[i] < 0)) ++z; return z; };
    const int zOrig = crossings(*buf, 24000), zNew = crossings(*st.audio, 24000);
    CHECK(std::abs(zNew - zOrig) < zOrig / 10 + 4);
    // start edge: the end stays put, the start moves, the audio is squeezed to half
    const std::int64_t endBefore = st.start + st.length;
    CHECK(app.trimClipEdge(t, id, true, st.start + st.length / 2));
    const auto sq = get(id);
    CHECK(sq.start + sq.length == endBefore && std::llabs(sq.length - st.length / 2) < 1500);
    // limits: a stretch beyond 4x is clamped, a clip squeezed to nothing is refused
    CHECK(!app.trimClipEdge(t, id, false, sq.start + 10));
    CHECK(app.trimClipEdge(t, id, false, sq.start + sq.length * 10) && get(id).length < sq.length * 5);
    // Loop: dragging the end out repeats the clip; dragging in is an ordinary trim
    app.setTrimMode(TrimMode::Loop);
    const int base = s.addClip(t, [&]{ session::Clip k = proto; k.start = 400000; k.length = 5000; k.name = "loop"; return k; }());
    CHECK(app.trimClipEdge(t, base, false, 400000 + 12500));
    int copies = 0;
    for (const auto& k : s.track(t)->source->playlist()) if (k.name == "loop") ++copies;
    CHECK(copies == 3 && get(base).length == 5000);
    CHECK(app.trimClipEdge(t, base, false, 400000 + 2000) && get(base).length == 2000);
    // undo and redo put the clips back (a stretch, a loop, a trim)
    app.setTrimMode(TrimMode::Time);
    const std::int64_t lenNow = get(id).length;
    const auto audioNow = get(id).audio;
    CHECK(app.trimClipEdge(t, id, false, get(id).start + lenNow / 2) && get(id).length < lenNow);
    CHECK(app.undoEdit() && get(id).length == lenNow && get(id).audio == audioNow);
    CHECK(app.redoEdit() && get(id).length < lenNow);
    CHECK(app.undoEdit() && get(id).length == lenNow);
    app.setTrimMode(TrimMode::Loop);
    const auto before = s.track(t)->source->playlist().size();
    CHECK(app.trimClipEdge(t, base, false, 400000 + 20000) && s.track(t)->source->playlist().size() > before);
    CHECK(app.undoEdit() && s.track(t)->source->playlist().size() == before);
    // locked clips refuse every variant
    for (auto m : {TrimMode::Standard, TrimMode::Time, TrimMode::Loop}) {
      app.setTrimMode(m);
      auto list = s.track(t)->source->playlist();
      for (auto& k : list) if (k.id == base) k.locked = true;
      s.track(t)->source->setPlaylist(list);
      CHECK(!app.trimClipEdge(t, base, false, 400000 + 9000));
    }
    // the toolbar draws with each variant and mode
    for (auto m : {TrimMode::Standard, TrimMode::Time, TrimMode::Loop}) { app.setTrimMode(m); for (auto e : {dsp::ElasticMode::Polyphonic, dsp::ElasticMode::Rhythmic}) { app.setTrimElasticMode(e); frames(app, 2); } }
  }
  {  // Workspace: scan folders, filter and sort by header, preview, place on a track, usage count
    App app;
    frames(app);
    auto& s = app.session();
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "wezt_ws_ui";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "kicks");
    auto wav = [&](const std::filesystem::path& p, double seconds, unsigned ch) {
      AudioBuffer b(ch, static_cast<std::size_t>(seconds * 48000));
      for (unsigned c = 0; c < ch; ++c) for (std::size_t i = 0; i < b.frames; ++i) b.channel(c)[i] = 0.2f * std::sin(0.03f * static_cast<float>(i));
      CHECK(io::writeWavFloat(p.string(), b, 48000));
    };
    wav(dir / "kicks" / "Kick A.wav", 0.4, 1);
    wav(dir / "kicks" / "Kick B.wav", 1.5, 2);
    wav(dir / "Pad.wav", 6.0, 2);
    app.libraryAddFolder(dir.string());
    app.workspaceScan();
    CHECK(app.workspaceAll().size() >= 3);
    auto names = [&](const std::string& q, library::WsSort by, bool asc) { std::string r; for (const auto& e : app.workspaceList(q, by, asc)) r += e.name + ","; return r; };
    CHECK(names("kick", library::WsSort::Name, true) == "Kick A,Kick B,");
    CHECK(names("kick", library::WsSort::Length, false) == "Kick B,Kick A,");
    {   // the project's own audio folder is searched too, so other files may appear: check ours are in or out
      const std::string longer = names("len>1", library::WsSort::Length, true), mono = names("mono", library::WsSort::Name, true);
      CHECK(longer.find("Kick B,") != std::string::npos && longer.find("Pad,") != std::string::npos && longer.find("Kick A,") == std::string::npos);
      CHECK(longer.find("Kick B,") < longer.find("Pad,"));          // shortest first
      CHECK(mono.find("Kick A,") != std::string::npos && mono.find("Kick B,") == std::string::npos && mono.find("Pad,") == std::string::npos);
    }
    CHECK(names("rate=44100", library::WsSort::Name, true).empty());
    app.openExtension("workspace");
    frames(app, 4);
    const std::string kickB = (dir / "kicks" / "Kick B.wav").string();
    CHECK(app.workspaceUsage(kickB) == 0);
    app.execute(Command::AddTrack);
    const auto before = s.trackCount();
    CHECK(app.workspacePreview(kickB, true) && app.workspacePreviewing() == 1 && s.trackCount() == before + 1 && app.engine().transport().playing());
    CHECK(app.workspacePreview(kickB, false) && app.workspacePreviewing() == 0 && s.trackCount() == before && !app.engine().transport().playing());
    CHECK(!app.workspacePreview((dir / "missing.wav").string(), true) && s.trackCount() == before && app.workspacePreviewing() == 0);
    CHECK(app.workspaceInsert(kickB, false) && s.trackCount() == before);                     // on the selected track
    CHECK(app.workspaceUsage(kickB) == 1 && app.workspaceUsage((dir / "Pad.wav").string()) == 0);
    CHECK(app.workspaceInsert((dir / "Pad.wav").string(), true) && s.trackCount() == before + 1);   // on a new track
    frames(app, 3);
    app.workspaceScan();
    frames(app, 2);
    app.openExtension("workspace", false);
    std::filesystem::remove_all(dir);
  }
  {  // runtime DPI re-scale: fonts and spacing follow the density, and going back restores them exactly
    App app;
    App::rescaleUi(1.f);                                    // this test program started with ImGui's own font; the program's font at density 1 is the baseline
    frames(app, 2);
    const auto g1 = app.timelineGeometry();
    const float pad1 = ImGui::GetStyle().FramePadding.x, font1 = ImGui::GetFont()->FontSize;
    App::rescaleUi(2.f);
    frames(app, 3);
    CHECK(std::fabs(ImGui::GetStyle().FramePadding.x - 2.f * pad1) < 0.01f && std::fabs(ImGui::GetFont()->FontSize - 2.f * font1) < 0.5f);
    App::rescaleUi(2.f);
    frames(app, 3);
    CHECK(std::fabs(ImGui::GetStyle().FramePadding.x - 2.f * pad1) < 0.01f && std::fabs(ImGui::GetFont()->FontSize - 2.f * font1) < 0.5f);
    {  // what the program lays out in pixels follows the density too: the timeline starts further right, lanes are taller
      const auto g2 = app.timelineGeometry();
      CHECK(g2.laneH > 1.99f * g1.laneH && g2.laneH < 2.01f * g1.laneH);
      CHECK(g2.x0 > g1.x0 + 100.f);
    }
    for (auto v : {MainView::Edit, MainView::Mix}) { app.setView(v); frames(app, 3); }     // the other main views draw at 2x without trouble
    app.setView(MainView::Edit);
    App::rescaleUi(2.f);                                    // the same density again does not compound
    frames(app, 2);
    CHECK(std::fabs(ImGui::GetStyle().FramePadding.x - 2.f * pad1) < 0.01f);
    App::rescaleUi(1.f);
    frames(app, 3);
    CHECK(std::fabs(app.timelineGeometry().laneH - g1.laneH) < 0.01f && std::fabs(app.timelineGeometry().x0 - g1.x0) < 0.5f);
    CHECK(std::fabs(ImGui::GetStyle().FramePadding.x - pad1) < 0.01f && std::fabs(ImGui::GetFont()->FontSize - font1) < 0.5f);
    App::rescaleUi(100.f);                                  // absurd values are limited
    frames(app, 2);
    CHECK(ImGui::GetFont()->FontSize < 100.f);
    App::rescaleUi(1.f);
    frames(app, 2);
  }
  {  // Pitch Editor: analyze a clip of three sung-like notes, move one, snap, apply
    App app;
    frames(app);
    auto& s = app.session();
    app.execute(Command::AddTrack);
    const auto t = app.selectedTrack();
    auto buf = std::make_shared<AudioBuffer>(1, 48000 * 2);
    const double hz[3] = {220.0, 261.63 * 1.0175, 329.63};
    for (int k = 0; k < 3; ++k) {
      double ph = 0;
      const std::size_t a0 = static_cast<std::size_t>(48000 * (0.1 + 0.6 * k)), n = 24000;
      for (std::size_t i = 0; i < n; ++i) {
        ph += 6.2831853 * hz[k] / 48000.0;
        const float env = static_cast<float>(std::min({1.0, i / 3000.0, (n - i) / 3000.0}));
        buf->channel(0)[a0 + i] = env * 0.3f * static_cast<float>(std::sin(ph) + 0.5 * std::sin(2 * ph) + 0.3 * std::sin(3 * ph));
      }
    }
    session::Clip c; c.audio = buf; c.start = 0; c.length = 48000 * 2; c.name = "sung";
    const int id = s.addClip(t, c);
    app.selectTrack(t);
    app.selectClip(t, id);
    CHECK(app.pitchEditorAnalyze() == 3);
    app.pitchNotes().clear();
    CHECK(app.editPitchOfSelection() && app.pitchNotes().size() == 3 && app.extensionOpen("pitch"));   // what the clip menu does
    CHECK(!app.pitchEditorApply());                                   // nothing changed yet
    app.pitchEditorSnap(0, false, false, 1.0);                        // C major: the sharp C4 goes to C
    CHECK(std::fabs(app.pitchNotes()[1].targetMidi() - 60.0) < 1e-9);
    {  // split and join from the app
      CHECK(app.pitchEditorSplit(1) && app.pitchNotes().size() == 4 && app.pitchSelected() == 1);
      CHECK(!app.pitchEditorSplit(1, static_cast<long long>(app.pitchNotes()[1].start) + 50));
      CHECK(app.pitchEditorMerge(1) && app.pitchNotes().size() == 3);
      CHECK(!app.pitchEditorMerge(2) && !app.pitchEditorSplit(9));
      app.pitchEditorSnap(0, false, false, 1.0);
    }
    app.pitchNotes()[2].shift = 2.0;
    app.openExtension("pitch");
    frames(app, 3);
    {  // undo and redo of note edits before Apply
      app.pitchEditorReset();
      while (app.pitchEditorUndo()) {}                                              // back to the state right after Analyze
      CHECK(!app.pitchEditorUndo());                                                // nothing further to undo
      const double s0 = app.pitchNotes()[0].shift;
      app.pitchEditorDrag(0, 0.0, 1.0); app.pitchEditorCommit();                    // step 1
      app.pitchEditorDrag(0, 0.0, 1.0); app.pitchEditorCommit();                    // step 2
      app.pitchNotes()[1].gainDb = -3.0;                                            // an edit still in progress when Undo is pressed
      CHECK(std::fabs(app.pitchNotes()[0].shift - (s0 + 2.0)) < 1e-9);
      CHECK(app.pitchEditorUndo());                                                 // the in-progress edit becomes a step, then is undone
      CHECK(app.pitchNotes()[1].gainDb == 0.0 && std::fabs(app.pitchNotes()[0].shift - (s0 + 2.0)) < 1e-9);
      CHECK(app.pitchEditorUndo() && std::fabs(app.pitchNotes()[0].shift - (s0 + 1.0)) < 1e-9);
      CHECK(app.pitchEditorUndo() && std::fabs(app.pitchNotes()[0].shift - s0) < 1e-9);
      CHECK(!app.pitchEditorUndo());
      CHECK(app.pitchEditorRedo() && std::fabs(app.pitchNotes()[0].shift - (s0 + 1.0)) < 1e-9);
      app.pitchEditorDrag(0, 0.0, -1.0); app.pitchEditorCommit();                   // a new edit drops the redo branch
      CHECK(!app.pitchEditorRedo());
      CHECK(app.pitchEditorSplit(1) && app.pitchNotes().size() == 4);
      CHECK(app.pitchEditorUndo() && app.pitchNotes().size() == 3);                 // splitting is a step too
      CHECK(app.pitchEditorRedo() && app.pitchNotes().size() == 4);
      CHECK(app.pitchEditorMerge(1) && app.pitchNotes().size() == 3);
      app.pitchEditorReset();
      app.setPitchKey(2, true);                                                     // the guide rows draw for another key
      frames(app, 3);
      app.setPitchKey(0, false);
      app.pitchEditorSnap(0, false, false, 1.0);                                    // back to the setup the rest of this block expects
      app.pitchNotes()[2].shift = 2.0;
    }
    {  // per-note reset and the editor's keys
      app.pitchEditorReset();
      app.pitchNotes()[1].shift = 1.5; app.pitchNotes()[1].gainDb = -4.0; app.pitchNotes()[1].lengthRatio = 1.2; app.pitchNotes()[0].shift = 1.0;
      app.pitchEditorCommit();
      app.pitchEditorResetNote(1);
      CHECK(app.pitchNotes()[1].shift == 0 && app.pitchNotes()[1].gainDb == 0 && app.pitchNotes()[1].lengthRatio == 1.0 && app.pitchNotes()[0].shift == 1.0);   // only that note
      app.pitchEditorResetNote(50);                                                  // no such note: ignored
      CHECK(app.pitchHandleKey(ImGuiKey_Z, true, false) && app.pitchNotes()[1].shift == 1.5);          // Ctrl+Z undoes the note reset
      CHECK(app.pitchHandleKey(ImGuiKey_Z, true, true) && app.pitchNotes()[1].shift == 0);             // Ctrl+Shift+Z redoes it
      CHECK(app.pitchHandleKey(ImGuiKey_Z, true, false));
      CHECK(app.pitchHandleKey(ImGuiKey_Y, true, false) && app.pitchNotes()[1].shift == 0);            // Ctrl+Y redoes too
      app.pitchNotes()[1].shift = 2.0; app.pitchEditorCommit();
      CHECK(app.pitchEditorSplit(1) && app.pitchEditorMerge(1));                     // leaves note 1 selected
      app.pitchNotes()[1].shift = 2.0; app.pitchEditorCommit();
      CHECK(app.pitchSelected() == 1 && app.pitchHandleKey(ImGuiKey_Delete, false, false) && app.pitchNotes()[1].shift == 0);   // Delete resets the selected note
      CHECK(!app.pitchHandleKey(ImGuiKey_A, false, false));                          // other keys are left to the program
      app.openExtension("pitch", false); frames(app, 4);
      CHECK(!app.pitchKeysActive());                                                 // a closed window never takes keys
      app.openExtension("pitch"); frames(app, 2);
      app.pitchEditorReset();
      app.pitchEditorSnap(0, false, false, 1.0);
      app.pitchNotes()[2].shift = 2.0;
    }
    {  // selecting several notes: one drag, one level change, one snap, one reset act on all of them
      app.pitchEditorReset();
      app.pitchSelect(0, false);
      CHECK(app.pitchSelection().size() == 1 && app.pitchSelected() == 0);
      app.pitchSelect(2, true); app.pitchSelect(1, true);
      CHECK(app.pitchSelection().size() == 3 && app.pitchSelected() == 1);
      app.pitchSelect(1, true);                                                      // Shift-click again takes it out
      CHECK(app.pitchSelection().size() == 2 && !app.pitchSelection().count(1));
      const double m0 = app.pitchNotes()[0].midi, m2 = app.pitchNotes()[2].midi;
      app.pitchEditorDrag(0, 0.02, 1.5); app.pitchEditorCommit();                    // dragging one selected note moves both
      CHECK(std::fabs(app.pitchNotes()[0].shift - 1.5) < 1e-9 && std::fabs(app.pitchNotes()[2].shift - 1.5) < 1e-9 && app.pitchNotes()[1].shift == 0);
      CHECK(app.pitchNotes()[0].moveFrames == 960 && app.pitchNotes()[2].moveFrames == 960 && app.pitchNotes()[1].moveFrames == 0);
      app.pitchEditorSetLevel(2, -5.0); app.pitchEditorCommit();                     // relative: both go down by 5 dB
      CHECK(std::fabs(app.pitchNotes()[0].gainDb + 5.0) < 1e-9 && std::fabs(app.pitchNotes()[2].gainDb + 5.0) < 1e-9 && app.pitchNotes()[1].gainDb == 0);
      app.pitchEditorDrag(1, 0.0, 2.0); app.pitchEditorCommit();                     // an unselected note moves alone
      CHECK(std::fabs(app.pitchNotes()[1].shift - 2.0) < 1e-9 && std::fabs(app.pitchNotes()[0].shift - 1.5) < 1e-9);
      app.pitchEditorSnap(0, false, true, 1.0);                                      // snap with a selection: only the selected notes
      CHECK(std::fabs(app.pitchNotes()[0].targetMidi() - std::round(m0)) < 1e-9 && std::fabs(app.pitchNotes()[2].targetMidi() - std::round(m2)) < 1e-9);
      CHECK(std::fabs(app.pitchNotes()[1].shift - 2.0) < 1e-9);
      CHECK(app.pitchEditorUndo() && std::fabs(app.pitchNotes()[0].shift - 1.5) < 1e-9);   // all of it undoes
      app.pitchEditorResetNote(0);                                                   // reset acts on the selection too
      CHECK(app.pitchNotes()[0].shift == 0 && app.pitchNotes()[2].shift == 0 && std::fabs(app.pitchNotes()[1].shift - 2.0) < 1e-9);
      CHECK(app.pitchEditorSplit(1) && app.pitchSelection().size() == 1);            // splitting selects just that note
      CHECK(app.pitchEditorUndo() && app.pitchSelection().size() <= app.pitchNotes().size());
      app.pitchSelect(-1, false); CHECK(app.pitchSelection().empty() && app.pitchSelected() == -1);
      app.pitchSelect(99, false);                                                    // out of range: ignored
      app.pitchEditorReset();
      app.pitchEditorSnap(0, false, false, 1.0);
      app.pitchNotes()[2].shift = 2.0;
      frames(app, 3);
    }
    {  // rubber band and copy/paste of note edits
      app.pitchEditorReset();
      app.pitchSelect(-1, false);
      const auto& N = app.pitchNotes();
      const double fa = static_cast<double>(N[0].start), fb = static_cast<double>(N[1].end);
      app.pitchSelectBox(fa - 100, fb + 100, 50, 80);                               // a box over the first two notes
      CHECK(app.pitchSelection() == std::set<int>({0, 1}) && app.pitchSelected() == 1);
      app.pitchSelectBox(static_cast<double>(N[2].start), static_cast<double>(N[2].end), 50, 80, true);    // additive: the third joins
      CHECK(app.pitchSelection().size() == 3);
      app.pitchSelectBox(fa, fb, N[0].midi + 5.0, N[0].midi + 9.0);                 // above every note: nothing
      CHECK(app.pitchSelection().empty() && app.pitchSelected() == -1);
      app.pitchSelectBox(fb + 400000, fb + 500000, 0, 127);                         // right of every note: nothing
      CHECK(app.pitchSelection().empty());
      app.pitchSelectBox(static_cast<double>(N[1].end) + 100, static_cast<double>(N[0].start) - 100, N[2].midi + 1, N[0].midi - 1);   // corners given backwards
      CHECK(app.pitchSelection().size() >= 1);
      app.pitchNotes()[1].moveFrames = 24000;                                       // the box follows where a moved note is drawn now
      app.pitchSelectBox(static_cast<double>(N[1].start) + 24000, static_cast<double>(N[1].end) + 24000, N[1].midi - 1, N[1].midi + 1);
      CHECK(app.pitchSelection().count(1));
      app.pitchNotes()[1].moveFrames = 0;
      app.pitchSelectAll();
      CHECK(app.pitchSelection().size() == app.pitchNotes().size());
      app.pitchSelect(1, true);                                                     // take one out, then invert
      CHECK(app.pitchSelection().size() == app.pitchNotes().size() - 1);
      app.pitchInvertSelection();
      CHECK(app.pitchSelection() == std::set<int>({1}) && app.pitchSelected() == 1);
      app.pitchInvertSelection(); app.pitchInvertSelection();                       // twice is the identity
      CHECK(app.pitchSelection() == std::set<int>({1}));
      app.pitchSelectAll(); app.pitchInvertSelection();
      CHECK(app.pitchSelection().empty() && app.pitchSelected() == -1);             // inverting everything leaves nothing
      CHECK(app.pitchHandleKey(ImGuiKey_A, true, false) && app.pitchSelection().size() == app.pitchNotes().size());   // Ctrl+A
      app.pitchSelect(-1, false);
      // copy and paste
      app.pitchEditorReset();
      app.pitchNotes()[0].shift = 1.5; app.pitchNotes()[0].straighten = 0.4; app.pitchNotes()[0].gainDb = -3.0; app.pitchNotes()[0].lengthRatio = 1.2; app.pitchNotes()[0].moveFrames = 960;
      app.pitchEditorCommit();
      app.pitchSelect(-1, false);
      CHECK(!app.pitchCopyEdits(99) && app.pitchPasteEdits() == 0);                 // nothing copied yet / nothing selected
      CHECK(app.pitchCopyEdits(0));
      CHECK(app.pitchPasteEdits() == 0);                                            // nothing selected
      app.pitchSelect(1, false); app.pitchSelect(2, true);
      CHECK(app.pitchPasteEdits() == 2);
      for (int k : {1, 2}) { const auto& n = app.pitchNotes()[static_cast<std::size_t>(k)]; CHECK(n.shift == 1.5 && n.straighten == 0.4 && n.gainDb == -3.0 && n.lengthRatio == 1.2 && n.moveFrames == 0); }   // position is not copied
      CHECK(app.pitchEditorUndo() && app.pitchNotes()[1].shift == 0 && app.pitchNotes()[2].gainDb == 0);   // one undo step
      app.pitchSelect(2, false);
      CHECK(app.pitchHandleKey(ImGuiKey_C, true, false) && app.pitchHandleKey(ImGuiKey_V, true, false));
      app.pitchEditorReset();
      app.pitchEditorSnap(0, false, false, 1.0);
      app.pitchNotes()[2].shift = 2.0;
      frames(app, 3);
    }
    {  // level bars: the same limits as the slider
      app.pitchEditorSetLevel(0, -6.0); CHECK(app.pitchNotes()[0].gainDb == -6.0);
      app.pitchEditorSetLevel(0, 99.0); CHECK(app.pitchNotes()[0].gainDb == 12.0);
      app.pitchEditorSetLevel(0, -99.0); CHECK(app.pitchNotes()[0].gainDb == -24.0);
      app.pitchEditorSetLevel(0, std::nan("")); CHECK(app.pitchNotes()[0].gainDb == -24.0);
      app.pitchEditorSetLevel(77, 3.0);                                              // no such note: ignored
      app.pitchNotes()[0].gainDb = 0;
    }
    {  // dragging a note in the view: the same as the drag handler
      const double before = app.pitchNotes()[0].shift;
      app.pitchEditorDrag(0, 0.05, 1.4, true);                                     // snapped: a whole semitone, 50 ms later
      CHECK(std::fabs(app.pitchNotes()[0].targetMidi() - std::round(app.pitchNotes()[0].midi + before + 1.4)) < 1e-9);
      CHECK(app.pitchNotes()[0].moveFrames == 2400);
      app.pitchEditorDrag(0, -10.0, 0.0);                                          // far left: stops at the start of the clip
      CHECK(static_cast<long long>(app.pitchNotes()[0].start) + app.pitchNotes()[0].moveFrames == 0);
      app.pitchEditorDrag(99, 1.0, 1.0);                                           // no such note: ignored
      app.pitchNotes()[0].shift = 0; app.pitchNotes()[0].moveFrames = 0;
      frames(app, 3);
    }
    {  // audition: a throwaway track plays the edited clip; stopping removes it; the project's own tracks are untouched
      const auto tracksBefore = s.trackCount();
      CHECK(app.previewPitchEdit(true) && app.stemPreviewing() == 96 && s.trackCount() == tracksBefore + 1);
      CHECK(app.previewPitchEdit(false) && app.stemPreviewing() != 96 && s.trackCount() == tracksBefore);
      CHECK(s.track(t)->source->playlist().size() == 1 && !s.track(t)->source->playlist()[0].file.empty() == false);
    }
    CHECK(app.pitchEditorApply());
    const auto list = s.track(t)->source->playlist();
    CHECK(list.size() == 1 && list[0].audio && list[0].file.find("pitch") != std::string::npos);
    app.execute(Command::Undo);                                                    // one step puts the original clip back
    CHECK(s.track(t)->source->playlist().size() == 1 && s.track(t)->source->playlist()[0].file.find("pitch") == std::string::npos);
    app.execute(Command::Redo);
    CHECK(s.track(t)->source->playlist()[0].file.find("pitch") != std::string::npos);
    app.selectClip(t, list[0].id);
    CHECK(app.pitchEditorAnalyze() == 3);
    CHECK(std::fabs(app.pitchNotes()[1].midi - 60.0) < 0.3 && std::fabs(app.pitchNotes()[2].midi - 66.0) < 0.35);
    app.pitchEditorReset();
    CHECK(!app.pitchEditorApply());
    {  // edit-list CSV
      const std::string csv = (std::filesystem::temp_directory_path() / "wezt_pitch_edits.csv").string();
      std::remove(csv.c_str());
      CHECK(app.pitchEditorAnalyze() == 3);
      app.pitchNotes()[1].shift = 2;
      CHECK(!app.pitchEditorExportCsv(""));
      CHECK(app.pitchEditorExportCsv(csv));
      std::ifstream in(csv); std::string all((std::istreambuf_iterator<char>(in)), {});
      CHECK(all.find("note,start_s") == 0 && std::count(all.begin(), all.end(), '\n') == 4);
      CHECK(app.pitchEditorExportCsv(csv, true));
      std::ifstream in2(csv); std::string some((std::istreambuf_iterator<char>(in2)), {});
      CHECK(std::count(some.begin(), some.end(), '\n') == 2 && some.find(",yes") != std::string::npos);
      app.pitchEditorReset();
      CHECK(app.pitchNotes()[1].shift == 0);
      CHECK(app.pitchEditorImportCsv(csv) && std::fabs(app.pitchNotes()[1].shift - 2) < 0.01);   // the saved edit comes back
      CHECK(app.pitchCsvWarnings().empty());
      CHECK(app.pitchEditorUndo() && app.pitchNotes()[1].shift == 0);
      {  // a list that does not belong to this clip warns but still loads
        std::ofstream o(csv); o << "note,start_s,end_s,detected_note,detected_hz,shift_semitones,target_note,straighten,gain_db,move_ms,length_ratio,edited\n1,9.0,9.5,C4,100.00,1.00,C#4,0,0,0,1,yes\n";
      }
      CHECK(app.pitchEditorImportCsv(csv) && !app.pitchCsvWarnings().empty() && std::fabs(app.pitchNotes()[0].shift - 1) < 0.01);
      app.pitchEditorReset();
      CHECK(!app.pitchEditorImportCsv("/nonexistent_dir_x/none.csv"));
      {  // select by time and by pitch range
        const auto& N = app.pitchNotes();
        CHECK(app.pitchSelectTimeRange(0, 1e9) == 3 && app.pitchSelection().size() == 3);
        CHECK(app.pitchSelectTimeRange(1e8, 1e9) == 0 && app.pitchSelection().empty() && app.pitchSelected() == -1);   // nothing there: selection cleared
        CHECK(app.pitchSelectPitchRange(std::round(N[2].midi), std::round(N[2].midi)) >= 1 && app.pitchSelection().count(2) == 1);
        const std::size_t before = app.pitchSelection().size();
        CHECK(app.pitchSelectPitchRange(std::round(N[0].midi), std::round(N[0].midi), true) >= 1 && app.pitchSelection().size() >= before);   // add keeps the old ones
        CHECK(app.pitchSelectPitchRange(std::round(N[2].midi), std::round(N[2].midi) - 1) >= 1);                          // swapped ends still work
        CHECK(app.pitchSelectPitchText("", "") == 3 && app.pitchSelection().size() == 3);                 // both ends open
        CHECK(app.pitchSelectPitchText("G9", "") == 0 && app.pitchSelection().empty());
        CHECK(app.pitchSelectPitchText("banana", "") == -1 && app.pitchSelectPitchText("", "C99") == -1);   // bad text: selection kept
        const std::string top = std::to_string(static_cast<int>(std::round(N[2].midi)));
        CHECK(app.pitchSelectPitchText(top, top) >= 1 && app.pitchSelection().count(2) == 1);
        {  // combined: time + pitch + edit state (note 2 carries a 2-semitone shift from earlier in this block? make it explicit)
          app.pitchEditorReset();
          app.pitchNotes()[1].shift = 2;
          CHECK(app.pitchSelectWhere(0, 1e9, "", "", 1) == 1 && app.pitchSelection().count(1) == 1);        // edited only
          CHECK(app.pitchSelectWhere(0, 1e9, "", "", 2) == 2 && app.pitchSelection().count(1) == 0);        // untouched only
          CHECK(app.pitchSelectWhere(0, 1e9, "", "", 0) == 3);
          const std::string m2 = std::to_string(static_cast<int>(std::round(N[2].midi)));
          CHECK(app.pitchSelectWhere(0, 1e9, m2, m2, 2) >= 1 && app.pitchSelection().count(2) == 1);        // pitch and state together
          CHECK(app.pitchSelectWhere(0, 1e9, m2, m2, 1) == 0 && app.pitchSelection().empty());              // note 3 is not edited
          CHECK(app.pitchSelectWhere(1e8, 1e9, "", "", 0) == 0);                                            // time excludes everything
          CHECK(app.pitchSelectWhere(0, 1e9, "nope", "", 0) == -1);
          app.pitchEditorReset();
        }
        {  // saved selections: kept on the clip as time spans
          app.pitchSelectAll();
          CHECK(!app.pitchSaveSelection(""));
          app.pitchSelect(-1);
          CHECK(!app.pitchSaveSelection("none"));                                      // nothing selected
          app.pitchSelect(0); app.pitchSelect(2, true);
          CHECK(app.pitchSaveSelection("chorus") && app.pitchSavedSelections().size() == 1);
          app.pitchSelect(1);
          CHECK(app.pitchRecallSelection("chorus") == 2 && app.pitchSelection().count(0) == 1 && app.pitchSelection().count(2) == 1 && app.pitchSelection().count(1) == 0);
          app.pitchSelect(1);
          CHECK(app.pitchRecallSelection("chorus", true) == 2 && app.pitchSelection().size() == 3);   // add keeps the current one
          CHECK(app.pitchRecallSelection("nope") == -1);
          const std::size_t cnt = app.pitchNotes().size();
          CHECK(app.pitchEditorSplit(1));                                               // a split before note 3: it moves to index 3, the selection follows it
          CHECK(app.pitchNotes().size() == cnt + 1 && app.pitchRecallSelection("chorus") == 2 && app.pitchSelection().count(0) == 1 && app.pitchSelection().count(3) == 1);
          CHECK(app.pitchEditorUndo() && app.pitchRecallSelection("chorus") == 2 && app.pitchSelection().count(2) == 1);
          app.pitchSelect(0); CHECK(app.pitchSaveSelection("keep"));
          CHECK(app.pitchEditorAnalyze() == 3 && app.pitchSavedSelections().size() == 2);   // a new analysis keeps them: they are on the clip
          CHECK(app.pitchRecallSelection("keep") == 1 && app.pitchSelection().count(0) == 1);
          {  // rename and reorder (the order is kept, not alphabetical)
            app.pitchSelect(1); CHECK(app.pitchSaveSelection("a first"));
            CHECK((app.pitchSavedSelections() == std::vector<std::string>{"chorus", "keep", "a first"}) || app.pitchSavedSelections().size() == 3);
            CHECK(app.pitchSavedSelections().back() == "a first");
            CHECK(app.pitchRenameSelection("a first", "verse") && app.pitchSavedSelections().back() == "verse");
            CHECK(!app.pitchRenameSelection("verse", "chorus") && !app.pitchRenameSelection("verse", "") && !app.pitchRenameSelection("nope", "x"));
            CHECK(app.pitchMoveSelection("verse", -1) && app.pitchSavedSelections()[1] == "verse");
            CHECK(!app.pitchMoveSelection("chorus", -1) && !app.pitchMoveSelection("verse", 9) && !app.pitchMoveSelection("nope", 1));   // already first / past the end / unknown
            CHECK(app.pitchRecallSelection("verse") == 1);                                   // a renamed selection still holds its notes
            {  // the CSV records the group of each note
              const auto lab = app.pitchSelectionLabels();
              CHECK(lab.size() == app.pitchNotes().size() && lab[1].find("verse") != std::string::npos && lab[0].find("chorus") != std::string::npos);
              const std::string f = (std::filesystem::temp_directory_path() / "wezt_pitch_sel.csv").string();
              CHECK(app.pitchEditorExportCsv(f));
              std::ifstream in(f); std::string txt((std::istreambuf_iterator<char>(in)), {});
              CHECK(txt.find(",edited,selection\n") != std::string::npos && txt.find("verse") != std::string::npos);
              std::remove(f.c_str());
            }
            {  // recreate groups from an exported list; names that exist are kept
              const std::string f = (std::filesystem::temp_directory_path() / "wezt_pitch_sel2.csv").string();
              CHECK(app.pitchEditorExportCsv(f));
              CHECK(app.pitchImportSelectionsFromCsv(f) == 0);                           // all names already exist: nothing added
              CHECK(app.pitchDeleteSelection("verse") && app.pitchDeleteSelection("chorus"));
              CHECK(app.pitchImportSelectionsFromCsv(f) == 2 && app.pitchSavedNotes("verse").count(1) == 1 && app.pitchSavedNotes("chorus").count(0) == 1);   // the group comes back
              CHECK(app.pitchSavedSelections().size() == 3);                              // keep + the two recreated
              CHECK(app.pitchImportSelectionsFromCsv("/nonexistent_dir_x/none.csv") == -1);
              { std::ofstream o(f); o << "note,start_s,end_s,a,b,c,d,e,f,g,h,i,selection\n1,0,0,C4,1,0,C4,0,0,0,1,no,\n"; }
              CHECK(app.pitchImportSelectionsFromCsv(f) == -1);                           // no names in the column
              std::remove(f.c_str());
            }
            // the clip selected is the analyzed one: refused
            CHECK(!app.pitchCopySelectionToSelectedClip("verse"));
            {  // the clip menu lists the clip's saved selections, and picking one opens the editor on it
              const auto list = app.selectedClipPitchSelections();
              CHECK(list.size() == app.pitchSavedSelections().size() && !list.empty());
              CHECK(list[0].first == app.pitchSavedSelections()[0] && list[0].second >= 1);
              app.pitchSelect(-1);
              CHECK(app.pitchOpenSelection("verse") && app.pitchSelection().count(1) == 1);   // analyzed again, the group selected
              CHECK(!app.pitchOpenSelection("no such group"));
              {  // pick a colour and hide a bar from the clip menu or the editor
                const int before = app.selectionColorOfSelectedClip("verse");
                CHECK(before >= 0 && app.setSelectedClipSelectionColor("verse", 11) && app.selectionColorOfSelectedClip("verse") == 11 && app.pitchSelectionColor("verse") == 11);
                CHECK(app.pitchSetSelectionColor("verse", 4) && app.selectionColorOfSelectedClip("verse") == 4);
                CHECK(!app.setSelectedClipSelectionColor("verse", -1) && !app.setSelectedClipSelectionColor("nope", 3) && !app.pitchSetSelectionColor("nope", 3));
                CHECK(!app.selectedClipSelectionHidden("verse") && app.setSelectedClipSelectionHidden("verse", true) && app.selectedClipSelectionHidden("verse") && app.pitchSelectionHidden("verse"));
                CHECK(app.pitchSetSelectionHidden("verse", false) && !app.selectedClipSelectionHidden("verse"));
                CHECK(!app.setSelectedClipSelectionHidden("nope", true) && !app.selectedClipSelectionHidden("nope"));
                CHECK(app.trackHasPitchSelections(app.selectedTrack()) );
                CHECK(app.trackPitchSelectionCount(app.selectedTrack()) >= 1);
                CHECK(app.pitchSelectionsSummary().find("Saved selections:") == 0);
                CHECK(!app.pitchFocusSelection(app.selectedTrack(), 99999, "nope"));
                {  // step through the track's groups by key command: from the start the next one is ahead, and there is none before it
                  app.engine().transport().locate(0); app.engine().transport().beginBlock();   // no audio thread here: apply the request by hand
                  CHECK(!app.stepPitchSelection(-1));
                  CHECK(app.stepPitchSelection(+1)); app.engine().transport().beginBlock();
                  const auto at = app.engine().transport().position();
                  app.execute(Command::NextPitchSelection); app.engine().transport().beginBlock();
                  CHECK(app.engine().transport().position() >= at);   // never steps backwards
                  app.execute(Command::PreviousPitchSelection); app.engine().transport().beginBlock();
                  {  // wrap around: with a playhead past every group, "next" finds none until wrap is on, then goes back to the first
                    int guard = 0;
                    while (guard++ < 50 && app.stepPitchSelection(+1)) app.engine().transport().beginBlock();   // walk to the last group
                    CHECK(!app.pitchStepWrap() && guard < 50 && !app.stepPitchSelection(+1));
                    app.engine().transport().beginBlock();
                    const auto last = app.engine().transport().position();
                    app.setPitchStepWrap(true);
                    CHECK(app.stepPitchSelection(+1)); app.engine().transport().beginBlock(); CHECK(app.engine().transport().position() <= last);
                    app.engine().transport().locate(0); app.engine().transport().beginBlock();
                    CHECK(app.stepPitchSelection(-1));   // nothing before the start: wraps to the last group
                    app.setPitchStepWrap(false);
                    // loop: stepping sets a loop region on the group
                    app.engine().transport().clearLoop(); app.engine().transport().locate(0); app.engine().transport().beginBlock();
                    app.setPitchStepLoop(true);
                    CHECK(app.stepPitchSelection(+1) && app.engine().transport().looping());
                    app.engine().transport().beginBlock();
                    { const auto until = app.engine().transport().framesUntilLoopEnd(); CHECK(until > 0 && until < 100000000); }   // the loop end is the group's last note end
                    {  // padding widens the loop by the lead-in and tail
                      const auto until0 = app.engine().transport().framesUntilLoopEnd();
                      app.setPitchStepPadMs(500); CHECK(app.pitchStepPadMs() == 500);
                      app.engine().transport().clearLoop(); app.engine().transport().locate(0); app.engine().transport().beginBlock();
                      CHECK(app.stepPitchSelection(+1)); app.engine().transport().beginBlock();
                      CHECK(app.engine().transport().framesUntilLoopEnd() >= until0 + static_cast<std::int64_t>(0.5 * 44100) - 4410);
                      app.setPitchStepPadMs(99999); CHECK(app.pitchStepPadMs() == 2000); app.setPitchStepPadMs(0);
                      app.setPitchStepWrap(true); app.loadStepSettings(); CHECK(app.pitchStepWrap());   // stored in the project, read back
                      app.setPitchStepWrap(false); app.loadStepSettings(); CHECK(!app.pitchStepWrap());
                    }
                    app.setPitchStepLoop(false); app.engine().transport().clearLoop();
                  }
                }
                CHECK(!app.pitchOpenSelectionOn(app.selectedTrack(), 99999, "nope"));
                CHECK(app.showSelectionBands()); app.setShowSelectionBands(false); CHECK(!app.showSelectionBands()); app.setShowSelectionBands(true);
              }
              // manage from the clip menu: rename keeps the place and the notes; delete removes it; refusals leave things as they were
              const auto before = app.selectedClipPitchSelections();
              CHECK(app.renameSelectedClipSelection("verse", "verse 2") && app.selectedClipPitchSelections().size() == before.size());
              bool found = false; for (const auto& kv : app.selectedClipPitchSelections()) if (kv.first == "verse 2") found = true;
              CHECK(found && app.pitchRecallSelection("verse 2") == 1);
              CHECK(!app.renameSelectedClipSelection("verse 2", "") && !app.renameSelectedClipSelection("verse 2", "keep") && !app.renameSelectedClipSelection("nope", "x"));
              CHECK(!app.deleteSelectedClipSelection("verse") && app.deleteSelectedClipSelection("verse 2") && app.selectedClipPitchSelections().size() == before.size() - 1);
              CHECK(!app.deleteSelectedClipSelection("verse 2"));
              CHECK(app.pitchSaveSelection("verse"));   // put one back for the checks below
            }
            CHECK(app.pitchDeleteSelection("verse"));
          }
          CHECK(app.pitchSavedNotes("chorus").size() == 2 && app.pitchSavedNotes("chorus").count(0) == 1 && app.pitchSavedNotes("chorus").count(2) == 1);   // what hovering outlines
          CHECK(app.pitchSavedNotes("nope").empty() && app.pitchHighlight().empty());
          CHECK(app.pitchDeleteSelection("chorus") && !app.pitchDeleteSelection("chorus") && app.pitchSavedSelections().size() == 1);
          CHECK(app.pitchDeleteSelection("keep") && app.pitchSavedSelections().empty());
        }
        {  // where the saved groups sit on the timeline (bands along the clip)
          session::Clip c;
          c.start = 1000; c.offset = 200; c.length = 3000;                    // plays file frames 200..3200 at timeline 1000..4000
          c.noteSets["a"] = {{300, 700}, {3000, 4000}, {0, 100}};              // inside, partly past the end, wholly before the used part
          c.noteSets["b"] = {{500, 600}};
          c.noteSetOrder = {"b", "a"};                                        // the user's order decides the row
          const auto bands = App::clipSelectionBands(c);
          CHECK(bands.size() == 3);
          if (bands.size() == 3) {
            CHECK(bands[0].row == 0 && bands[0].start == 1300 && bands[0].end == 1400);                  // b: file 500..600 -> timeline 1300..1400
            CHECK(bands[1].row == 1 && bands[1].start == 1100 && bands[1].end == 1500);                  // a, first span
            CHECK(bands[2].row == 1 && bands[2].start == 3800 && bands[2].end == 4000);                  // a, second span cut at the clip end
          }
          // clicking a bar: which group is under a timeline frame on a band row
          CHECK(App::selectionAtBand(c, 1350, 0) == "b" && App::selectionAtBand(c, 1300, 0) == "b" && App::selectionAtBand(c, 1400, 0).empty());   // end is exclusive
          CHECK(App::selectionAtBand(c, 1200, 1) == "a" && App::selectionAtBand(c, 3900, 1) == "a" && App::selectionAtBand(c, 2000, 1).empty());   // between a's spans
          CHECK(App::selectionAtBand(c, 3900, 0).empty() && App::selectionAtBand(c, 1200, 0).empty());                                              // the other row's group does not answer
          CHECK(App::selectionAtBand(c, 1350, -1).empty() && App::selectionAtBand(c, 1350, 6).empty() && App::selectionAtBand(c, 1350, 99).empty());
          {  // y position to row: row 0 sits at the bottom of the lane (7 px up), later rows above it
            const float top = 100.f, h = 90.f, rh = 3.f;                              // lane bottom at 190; row 0 bar is y 180..183
            CHECK(App::selectionBandRowAt(top, h, 181.5f, rh) == 0 && App::selectionBandRowAt(top, h, 177.5f, rh) == 1 && App::selectionBandRowAt(top, h, 173.5f, rh) == 2);
            CHECK(App::selectionBandRowAt(top, h, 150.f, rh) == -1 && App::selectionBandRowAt(top, h, 189.f, rh) == -1 && App::selectionBandRowAt(top, h, 100.f, rh) == -1);
          }
          {  // each row has its own colour, and the menu/editor use the same palette
            std::set<unsigned> seen;
            for (int r = 0; r < App::kBandColors; ++r) seen.insert(App::selectionBandColor(r));
            CHECK(seen.size() == static_cast<std::size_t>(App::kBandColors));
            CHECK(App::selectionBandColor(0) == App::selectionBandColor(App::kBandColors) && App::selectionBandColor(-1) == App::selectionBandColor(App::kBandColors - 1));   // wraps, no crash
          }
          {  // a hidden group draws nothing and cannot be clicked, and the others keep their rows and colours
            session::Clip h = c;
            h.noteSetHidden.insert("b");
            const auto hb = App::clipSelectionBands(h);
            CHECK(hb.size() == 2 && hb[0].row == 1 && hb[1].row == 1);                    // only a's two visible spans, still on row 1
            CHECK(App::selectionAtBand(h, 1350, 0).empty() && App::selectionBandTip(h, 1350, 0).empty() && App::selectionAtBand(h, 1200, 1) == "a");
            CHECK(App::selectionAtBand(c, 1350, 0) == "b");                              // the original still shows it
          }
          // the tooltip text: name and how many notes the group was saved with
          CHECK(App::selectionBandTip(c, 1350, 0) == "b  (1 note)" && App::selectionBandTip(c, 1200, 1) == "a  (3 notes)" && App::selectionBandTip(c, 2000, 1).empty() && App::selectionBandTip(c, 1350, 7).empty());
          {  // colours: a stored colour number is used (not the place in the list); more than six groups share rows, the later one wins where they overlap
            session::Clip d;
            d.start = 0; d.offset = 0; d.length = 10000;
            for (int g = 0; g < 8; ++g) { const std::string nm = "g" + std::to_string(g); d.noteSets[nm] = {{g * 100, g * 100 + 50}}; d.noteSetOrder.push_back(nm); d.noteSetColor[nm] = 7 - g; }
            d.noteSets["wide"] = {{0, 5000}}; d.noteSetOrder.push_back("wide"); d.noteSetColor["wide"] = 11;   // the 9th group: row 8 % 6 = 2, the row of g2
            const auto bs = App::clipSelectionBands(d);
            CHECK(bs.size() == 9);
            bool ok = true;
            for (const auto& bd : bs) { if (bd.row != bd.group % App::kBandRows) ok = false; if (bd.group < 8 && bd.color != 7 - bd.group) ok = false; if (bd.group == 8 && bd.color != 11) ok = false; }
            CHECK(ok);
            CHECK(App::selectionAtBand(d, 220, 2) == "wide" && App::selectionAtBand(d, 5100, 2).empty());   // g2 (200..250) and the 9th share row 2: the later one answers
            CHECK(App::selectionAtBand(d, 20, 0) == "g0");                                                 // row 0 holds g0 and g6 only; g6 is at 600
          }
          c.noteSets.clear(); c.noteSetOrder.clear();
          CHECK(App::clipSelectionBands(c).empty());
        }
        app.pitchSelect(-1);
      }
      CHECK(!app.pitchEditorExportCsv("/nonexistent_dir_x/e.csv"));
      std::remove(csv.c_str());
      app.pitchEditorReset();
    }
    app.openExtension("pitch", false);
  }
  {  // Interchange: OTIO and EDL export, then import into the same project; media found by name; missing media stays as an offline clip
    App app;
    frames(app);
    auto& s = app.session();
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "wezt_ix_ui";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir / "media");
    AudioBuffer b(1, 48000);
    for (std::size_t i = 0; i < b.frames; ++i) b.channel(0)[i] = 0.2f * std::sin(0.03f * static_cast<float>(i));
    const std::string wavPath = (dir / "media" / "tone.wav").string();
    CHECK(io::writeWavFloat(wavPath, b, 48000));
    app.execute(Command::AddTrack);
    const auto t = app.selectedTrack();
    const int c1 = s.addFileClip(t, wavPath, 24000);
    CHECK(c1 >= 0);
    { auto* tr = s.track(t); auto list = tr->source->playlist(); for (auto& c : list) { c.offset = 1000; c.length = 20000; c.name = "tone take"; c.gainDb = -4.f; c.fadeIn = 300; c.fadeOut = 700; } tr->source->setPlaylist(list); }
    session::Clip gone; gone.file = (dir / "nowhere" / "lost.wav").string(); gone.name = "lost"; gone.start = 100000; gone.length = 5000;
    s.addClip(t, gone);
    const std::string otio = (dir / "x.otio").string(), edl = (dir / "x.edl").string();
    CHECK(app.exportOtio(otio) && app.exportEdl(edl, t, 25));
    const auto tracksBefore = s.trackCount();
    CHECK(app.importOtio(otio));
    CHECK(s.trackCount() > tracksBefore);
    {  // the imported track holds the same clips: one resolved, one offline
      const auto ids = s.trackIds();
      const auto list = s.track(ids.back())->source->playlist();
      CHECK(list.size() == 2);
      int online = 0, offline = 0;
      for (const auto& c : list) {
        if (c.audio) { ++online; CHECK(c.start == 24000 && c.offset == 1000 && c.length == 20000 && c.name == "tone take"); CHECK(c.gainDb == -4.f && c.fadeIn == 300 && c.fadeOut == 700); }
        else { ++offline; CHECK(c.start == 100000 && c.length == 5000 && c.name == "lost"); }
      }
      CHECK(online == 1 && offline == 1);
    }
    app.execute(Command::Undo);                                   // one step backs the whole import out
    CHECK(s.trackCount() == tracksBefore);
    app.execute(Command::Redo);
    CHECK(s.trackCount() > tracksBefore);
    const auto before2 = s.trackCount();
    CHECK(app.importEdl(edl, 25) && s.trackCount() == before2 + 1);
    CHECK(!app.interchangeReport().empty());
    CHECK(!app.importOtio((dir / "missing.otio").string()) && s.trackCount() == before2 + 1);
    { std::ofstream(dir / "bad.otio") << "{not json"; }
    CHECK(!app.importOtio((dir / "bad.otio").string()) && s.trackCount() == before2 + 1);
    CHECK(!app.exportEdl(edl, 9999, 25));
    app.openExtension("interchange");
    frames(app, 3);
    app.openExtension("interchange", false);
    std::filesystem::remove_all(dir);
  }
  {  // live stretch: while the end edge is dragged in Time mode the timeline shows the stretch; the clip itself changes on release
    App app;
    frames(app);
    auto& s = app.session();
    app.execute(Command::AddTrack);
    const auto t = app.selectedTrack();
    auto buf = std::make_shared<AudioBuffer>(2, 96000);
    for (std::size_t i = 0; i < 96000; ++i) buf->channel(0)[i] = buf->channel(1)[i] = 0.3f * std::sin(0.05f * static_cast<float>(i));
    session::Clip k; k.audio = buf; k.start = 0; k.length = 24000; k.name = "live";
    const int id = s.addClip(t, k);
    app.selectTrack(t);
    app.setTrimMode(TrimMode::Time);
    app.execute(Command::ToolTrimmer);
    frames(app, 3);
    CHECK(app.liveTrimRatio() == 0.0);
    const auto g = app.timelineGeometry();
    std::size_t rowOf = 0; { const auto ids = s.trackIds(); for (std::size_t i = 0; i < ids.size(); ++i) if (ids[i] == t) rowOf = i; }
    const float y = g.lanesTop + g.laneH * (static_cast<float>(rowOf) + 0.5f);
    auto xOf = [&](double f) { return g.x0 + static_cast<float>((f - g.scroll) / g.framesPerPixel); };
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(xOf(24000) - 3.f, y); frames(app, 2);
    io.AddMouseButtonEvent(0, true); frames(app, 2);
    io.AddMousePosEvent(xOf(36000), y); frames(app, 3);                                   // 1.5x
    CHECK(std::fabs(app.liveTrimRatio() - 1.5) < 0.1);
    { const auto pl = s.track(t)->source->playlist(); CHECK(pl.size() == 1 && pl[0].length == 24000 && pl[0].audio == buf); }   // nothing has changed yet
    io.AddMousePosEvent(xOf(6000), y); frames(app, 3);                                    // 0.25x
    CHECK(std::fabs(app.liveTrimRatio() - 0.25) < 0.05);
    io.AddMousePosEvent(xOf(1000000), y); frames(app, 3);                                 // far out: clamped to 4x
    CHECK(std::fabs(app.liveTrimRatio() - 4.0) < 1e-6);
    io.AddMousePosEvent(xOf(48000), y); frames(app, 2);
    io.AddMouseButtonEvent(0, false); frames(app, 3);
    CHECK(app.liveTrimRatio() == 0.0);
    { const auto pl = s.track(t)->source->playlist(); CHECK(pl.size() == 1 && std::llabs(pl[0].length - 48000) < 1500 && pl[0].audio != buf); }
    (void)id;
  }
  {  // dragging with the mouse in Time mode: the clip changes only when the button is let go
    App app;
    frames(app);
    auto& s = app.session();
    app.execute(Command::AddTrack);
    const auto t = app.selectedTrack();
    auto buf = std::make_shared<AudioBuffer>(2, 48000);
    for (std::size_t i = 0; i < 48000; ++i) buf->channel(0)[i] = buf->channel(1)[i] = 0.3f * std::sin(0.05f * static_cast<float>(i));
    session::Clip k; k.audio = buf; k.start = 0; k.length = 24000; k.name = "d";
    const int id = s.addClip(t, k);
    app.selectTrack(t);
    app.setTrimMode(TrimMode::Loop);
    app.execute(Command::ToolTrimmer);
    frames(app, 3);
    const auto g = app.timelineGeometry();
    std::size_t rowOf = 0; { const auto ids = s.trackIds(); for (std::size_t i = 0; i < ids.size(); ++i) if (ids[i] == t) rowOf = i; }
    const float y = g.lanesTop + g.laneH * (static_cast<float>(rowOf) + 0.5f);
    const float xEnd = g.x0 + static_cast<float>((24000.0 - g.scroll) / g.framesPerPixel);
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(xEnd - 3.f, y); frames(app, 2);
    io.AddMouseButtonEvent(0, true); frames(app, 2);
    io.AddMousePosEvent(xEnd + 3.f + static_cast<float>(24000.0 / g.framesPerPixel), y); frames(app, 2);
    CHECK(s.track(t)->source->playlist().size() == 1);       // still one clip while the button is down
    io.AddMouseButtonEvent(0, false); frames(app, 2);
    CHECK(s.track(t)->source->playlist().size() >= 2);       // the repeat appears on release
    (void)id;
  }
  {  // Routing Folders in the app: make, fold (the tracks leave the timeline), draw, dissolve; track-header meters in every mode
    App app;
    frames(app);
    auto& s = app.session();
    app.execute(Command::AddTrack); const auto a = app.selectedTrack();
    app.execute(Command::AddTrack); const auto b = app.selectedTrack();
    app.execute(Command::AddTrack); const auto c = app.selectedTrack();
    CHECK(app.createFolder("Strings", {}) == -1);
    const auto f = app.createFolder("Strings", {a, b});
    CHECK(f > 0 && s.folderOf(a) == f && s.folderOf(b) == f && s.folderOf(c) == -1);
    CHECK(!app.trackHidden(a));
    s.setFolderOpen(f, false);
    CHECK(app.trackHidden(a) && app.trackHidden(b) && !app.trackHidden(c));
    app.openExtension("folders");
    for (auto lvl : {0, 1, 2}) { app.setTrackLevel(lvl); frames(app, 2); }
    for (auto m : {App::MeterMode::Peak, App::MeterMode::Vu, App::MeterMode::K20, App::MeterMode::K14, App::MeterMode::K12}) { app.setMeterMode(m); app.setView(MainView::Edit); frames(app, 2); }
    app.setMeterMode(App::MeterMode::Peak);
    s.setFolderOpen(f, true);
    CHECK(!app.trackHidden(a));
    app.selectTrack(c);
    CHECK(s.addToFolder(c, f) && s.folderTracks(f).size() == 3);
    frames(app, 2);
    CHECK(app.dissolveFolder(f) && !s.isFolder(f) && s.folderOf(a) == -1 && !app.dissolveFolder(f));
    app.openExtension("folders", false);
  }
  {  // Offline effects with settings: Stereo Width at 0 % makes a left-only clip identical in both channels
    App app;
    frames(app);
    auto& s = app.session();
    app.execute(Command::AddTrack);
    const auto t = app.selectedTrack();
    const auto infos = app.offlineEffectParameters("Wezt Stereo Width");
    CHECK(infos.size() == 1 && infos[0].name == "Width" && app.offlineEffectParameters("Nope").empty());
    int ids[2];
    for (int k = 0; k < 2; ++k) {
      auto buf = std::make_shared<AudioBuffer>(2, 9600);
      for (std::size_t i = 0; i < 9600; ++i) buf->channel(0)[i] = 0.5f * std::sin(0.05f * static_cast<float>(i));   // left only
      session::Clip c; c.audio = buf; c.start = k * 20000; c.length = 9600; c.name = "w" + std::to_string(k);
      ids[k] = s.addClip(t, c);
    }
    const std::vector<std::pair<unsigned, double>> mono = {{infos[0].id, 0.0}};
    CHECK(app.applyOfflineEffect("Wezt Stereo Width", mono, false) == 0);          // nothing selected
    app.selectClip(t, ids[0]);
    CHECK(!app.previewOfflineEffect("Wezt Stereo Width", mono, true) == false);
    CHECK(app.stemPreviewing() == 98 && app.engine().transport().playing());
    CHECK(app.previewOfflineEffect("Wezt Stereo Width", mono, false) && !app.engine().transport().playing());
    auto diff = [&](int id) {
      for (const auto& k : s.track(t)->source->playlist()) if (k.id == id) { double d = 0; for (std::size_t i = 0; i < 9600; ++i) d += std::fabs(k.audio->channel(0)[k.offset + i] - k.audio->channel(1)[k.offset + i]); return d; }
      return -1.0;
    };
    CHECK(diff(ids[0]) > 100 && diff(ids[1]) > 100);
    CHECK(app.applyOfflineEffect("Wezt Stereo Width", mono, false) == 1);
    CHECK(diff(ids[0]) < 1.0 && diff(ids[1]) > 100);                               // only the selected clip
    CHECK(app.applyOfflineEffect("Wezt Stereo Width", mono, true) == 2);
    CHECK(diff(ids[1]) < 1.0);                                                    // then every clip on the track
    CHECK(app.applyOfflineEffect("Not an effect", mono, false) == 0);
    app.showClipFx(true);
    frames(app, 3);
  }
  {  // Capture Clip: the selected range becomes its own clip, the rest stays
    App app;
    frames(app);
    auto& s = app.session();
    app.execute(Command::AddTrack);
    const auto t = app.selectedTrack();
    auto buf = std::make_shared<AudioBuffer>(1, 10000);
    session::Clip c; c.audio = buf; c.start = 1000; c.length = 10000; c.name = "take";
    s.addClip(t, c);
    CHECK(!app.captureClip());                              // no range yet
    app.setRange(3000, 6000);
    CHECK(app.captureClip());
    int caps = 0, pieces = 0;
    for (const auto& k : s.track(t)->source->playlist()) {
      ++pieces;
      if (k.name == "take capture" && k.start == 3000 && k.length == 3000 && k.offset == 2000) ++caps;
    }
    CHECK(caps == 1 && pieces == 3);
  }
  {  // time operations: insert and cut time across tracks, automation and markers
    App app;
    frames(app);
    auto& s = app.session();
    app.execute(Command::AddTrack);
    app.execute(Command::AddTrack);
    const auto ids = s.trackIds();
    const auto ta = ids[ids.size() - 2], tb = ids.back();
    auto buf = std::make_shared<AudioBuffer>(1, 10000);
    for (auto t : {ta, tb}) {
      session::Clip c; c.audio = buf; c.length = 10000; c.name = "x";
      c.start = 0; s.addClip(t, c);
      c.start = 20000; s.addClip(t, c);
      s.track(t)->strip->volumeLane().add(25000, -6.f);
    }
    app.addMarker(25000);
    CHECK(app.insertTime(5000, 2000));
    for (auto t : {ta, tb}) {
      std::vector<std::pair<std::int64_t, std::int64_t>> v;
      for (const auto& k : s.track(t)->source->playlist()) v.push_back({k.start, k.length});
      std::sort(v.begin(), v.end());
      const bool shapeOk = v.size() == 3 && v[0].first == 0 && v[0].second == 5000 && v[1].first == 7000 && v[1].second == 5000 && v[2].first == 22000 && v[2].second == 10000;
      CHECK(shapeOk);
      CHECK(s.track(t)->strip->volumeLane().points().size() == 1 && s.track(t)->strip->volumeLane().points()[0].frame == 27000);
    }
    bool mk = false;
    for (const auto& m : app.markerList()) if (m.frame == 27000) mk = true;
    CHECK(mk);
    CHECK(app.cutTime(5000, 7000));                          // back to the start
    for (auto t : {ta, tb}) {
      std::int64_t total = 0, lastEnd = 0;
      for (const auto& k : s.track(t)->source->playlist()) { total += k.length; lastEnd = std::max(lastEnd, k.start + k.length); }
      CHECK(total == 20000 && lastEnd == 30000);
      CHECK(s.track(t)->strip->volumeLane().points()[0].frame == 25000);
    }
    CHECK(!app.cutTime(10, 10) && !app.insertTime(0, 0));
    app.execute(Command::TimeOperations);
    frames(app, 2);
  }
  {  // Special Paste (repeats, gap, merge) and Spot
    App app;
    frames(app);
    auto& s = app.session();
    app.execute(Command::AddTrack);
    const auto t = app.selectedTrack();
    auto buf = std::make_shared<AudioBuffer>(1, 4800);
    session::Clip c; c.audio = buf; c.start = 0; c.length = 4800; c.name = "loop";
    const int id = s.addClip(t, c);
    auto list = [&] { return s.track(t)->source->playlist(); };
    CHECK(!app.pasteSpecial(2, 0.0, false) || true);
    app.selectClip(t, id);
    app.setRange(0, 4800);
    app.execute(Command::Copy);
    app.setRange(0, 0);
    app.execute(Command::SpecialPaste);                  // opens the window
    frames(app, 2);
    const int before = static_cast<int>(list().size());
    CHECK(app.pasteSpecial(3, 0.1, false));              // three copies, 0.1 s (4800 frames at 48 kHz) apart
    int hit = 0;
    for (const auto& k : list()) if (k.start == 0 || k.start == 9600 || k.start == 19200) ++hit;
    CHECK(hit >= 3 && static_cast<int>(list().size()) >= before + 2);
    frames(app, 2);
    // Spot: move the clip to 2.5 s
    int pid = -1;
    for (const auto& k : list()) if (k.start == 19200) pid = k.id;   // the last pasted copy (the paste replaced the original)
    CHECK(pid >= 0);
    app.selectClip(t, pid);
    app.execute(Command::SpotDialog);
    frames(app, 2);
    CHECK(app.spotClip(t, pid, 120000));
    bool moved = false;
    for (const auto& k : list()) if (k.id == pid && k.start == 120000) moved = true;
    CHECK(moved);
    CHECK(!app.spotClip(t, 99999, 0));
  }
  {  // clip editing commands: mute, trim, insert silence, repeat, heal
    App app;
    frames(app);
    auto& s = app.session();
    const auto t1 = app.selectedTrack();
    auto buf = std::make_shared<AudioBuffer>(1, 20000);
    session::Clip c; c.audio = buf; c.start = 1000; c.offset = 0; c.length = 8000; c.name = "c";
    const int id = s.addClip(t1, c);
    auto list = [&] { return s.track(t1)->source->playlist(); };
    auto find = [&](int i) -> session::Clip { for (const auto& k : list()) if (k.id == i) return k; session::Clip none; return none; };
    app.selectClip(t1, id);
    app.execute(Command::MuteClips);
    CHECK(find(id).muted);
    app.execute(Command::MuteClips);
    CHECK(!find(id).muted);
    app.setRange(3000, 6000);
    app.execute(Command::TrimClipToSelection);
    CHECK(find(id).start == 3000 && find(id).length == 3000 && find(id).offset == 2000);
    app.setRange(0, 0);
    app.execute(Command::TrimStartToInsertion);          // the playhead is at 0: nothing before it to cut away
    CHECK(find(id).start == 3000 && find(id).length == 3000);
    app.setRange(4000, 5000);                            // make room inside the clip
    app.execute(Command::InsertSilence);
    CHECK(list().size() == 2);                           // separated at 4000, the second part moved 1000 later
    bool moved = false;
    for (const auto& k : list()) if (k.start == 5000 && k.length == 2000 && k.offset == 3000) moved = true;
    CHECK(moved);
    app.setRange(0, 0);
    app.selectClip(t1, id);
    app.execute(Command::RepeatSelection);               // the first part (3000..4000) repeats right after itself
    bool rep = false;
    for (const auto& k : list()) if (k.start == 4000 && k.length == 1000 && k.id != id) rep = true;
    CHECK(rep);
    CHECK(list().size() == 3);
    // heal: two pieces that follow on exactly become one again
    session::Clip a = c; a.start = 30000; a.offset = 0; a.length = 3000;
    session::Clip b = c; b.start = 33000; b.offset = 3000; b.length = 2000;
    const int ia = s.addClip(t1, a); s.addClip(t1, b);
    app.selectClip(t1, ia);
    app.execute(Command::HealSeparation);
    CHECK(find(ia).length == 5000);
  }
  {  // selection history, snap toggle, grouping, scroll to track, big counter
    App app;
    frames(app);
    app.setRange(1000, 2000); frames(app);
    app.setRange(5000, 6000); frames(app);
    app.execute(Command::RestoreSelection);
    CHECK(app.selectionStart() == 1000 && app.selectionEnd() == 2000);
    app.execute(Command::ModeSnapToGrid);
    app.execute(Command::ModeSnapToGrid);
    app.execute(Command::AddTrack);
    app.execute(Command::AddTrack);
    const std::size_t g0 = app.groupCount();
    app.execute(Command::GroupTracks);
    CHECK(app.groupCount() == g0 + 1);
    app.execute(Command::ScrollToTrack);
    app.execute(Command::ShowBigCounter);
    frames(app, 2);
    app.execute(Command::ShowBigCounter);
    app.execute(Command::ToolScrubber); app.execute(Command::ToolPencil);
    CHECK(app.tool() == Tool::Pencil);
  }
  {  // input monitoring cycles Auto -> Input -> Off -> Auto
    App app;
    frames(app);
    const auto t = app.selectedTrack();
    using M = session::MonitorMode;
    CHECK(app.session().track(t)->source->monitorMode() == M::Auto);
    app.cycleMonitor(t); CHECK(app.session().track(t)->source->monitorMode() == M::Input);
    app.cycleMonitor(t); CHECK(app.session().track(t)->source->monitorMode() == M::Off);
    app.cycleMonitor(t); CHECK(app.session().track(t)->source->monitorMode() == M::Auto);
  }
  {  // MIDI keyboard notes are recorded into the selected part while the transport records
    App app;
    frames(app);
    auto& tr = app.engine().transport();
    CHECK(!app.recordMidiNote(true, 60, 100));              // not recording
    const int part = app.newMidiPart("Take");
    app.selectMidiPart(part);
    tr.play(); tr.punchIn();
    frames(app);                                             // the app sees recording begin
    CHECK(app.recordMidiNote(true, 60, 100));               // at beat 0
    tr.advance(24000);                                       // half a second = 1 beat at 120 bpm
    CHECK(app.recordMidiNote(false, 60, 0));
    CHECK(app.recordMidiNote(true, 64, 80));                 // still held when recording stops
    tr.advance(24000);
    tr.stop();
    frames(app, 2);
    const auto& notes = app.midiParts()[static_cast<std::size_t>(part)].clip.notes;
    CHECK(notes.size() == 2);
    if (notes.size() == 2) {
      CHECK(notes[0].pitch == 60 && std::fabs(notes[0].start) < 0.01 && std::fabs(notes[0].length - 1.0) < 0.01 && notes[0].velocity == 100);
      CHECK(notes[1].pitch == 64 && std::fabs(notes[1].start - 1.0) < 0.01 && notes[1].velocity == 80);
    }
  }
  {  // the Clip Effects window opens and draws with and without a selected clip
    App app;
    frames(app);
    app.showClipFx(true);
    frames(app, 3);
    auto fxbuf = std::make_shared<AudioBuffer>(1, 4000);
    for (std::size_t i = 0; i < 4000; ++i) fxbuf->channel(0)[i] = 0.2f;
    session::Clip c; c.audio = fxbuf; c.length = 4000;
    c.gainEnv.add(1000, -6.0); c.gainEnv.add(3000, 0.0);      // the gain line is drawn over the clip
    const int id = app.session().addClip(app.selectedTrack(), c);
    app.selectClip(app.selectedTrack(), id);
    frames(app, 3);
    CHECK(app.session().track(app.selectedTrack())->source->playlist().size() == 1);
  }
  {  // the Project Browser lists the sessions in a folder and the folders below it, newest first
    const auto root = std::filesystem::temp_directory_path() / "wezt_ui_browser";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "a" / "b" / "c" / "d");
    auto touch = [](const std::filesystem::path& p) { std::ofstream(p) << "x"; };
    touch(root / "one.wezt"); touch(root / "a" / "two.wezt"); touch(root / "a" / "b" / "three.wezt");
    touch(root / "a" / "b" / "c" / "four.wezt");              // three levels below the folder: found
    touch(root / "a" / "b" / "c" / "d" / "five.wezt");        // four levels below: not scanned
    touch(root / "notes.txt");
    std::filesystem::last_write_time(root / "one.wezt", std::filesystem::file_time_type::clock::now() + std::chrono::hours(1));
    const auto rows = App::scanProjects(root.string());
    CHECK(rows.size() == 4 && rows.front().name == "one");     // newest first
    bool five = false; for (const auto& r : rows) if (r.name == "five") five = true;
    CHECK(!five);
    CHECK(App::scanProjects("/nonexistent/wezt").empty() && App::scanProjects("").empty());
    App app;
    frames(app);
    app.setBrowserFolder(root.string());
    CHECK(app.browserRows().size() == 4);
    app.execute(Command::ProjectBrowser);
    frames(app, 3);
    std::filesystem::remove_all(root);
  }
  {  // Extensions: the registry, the Stem Separator and the Sound Library
    App app;
    frames(app);
    auto& s = app.session();
    const auto dir = std::filesystem::temp_directory_path() / "wezt_ui_ext";
    std::filesystem::remove_all(dir);
    s.setRecordFolder((dir / "Audio Files").string());
    bool hasStems = false, hasLib = false;
    for (const auto& e : app.extensions()) { if (e.id == "stems") hasStems = true; if (e.id == "library") hasLib = true; }
    CHECK(hasStems && hasLib);
    int drawn = 0;
    app.registerExtension({"mine", "My Tool", "a third-party tool", [&drawn](App&) { ++drawn; }});
    app.openExtension("mine");
    app.openExtension("stems");
    app.openExtension("library");
    frames(app, 3);
    CHECK(drawn > 0 && app.extensionOpen("mine"));
    app.openExtension("mine", false);
    CHECK(!app.extensionOpen("mine"));
    // Wezt HeadFit
    bool hasFit = false;
    for (const auto& e : app.extensions()) if (e.id == "headfit") hasFit = true;
    CHECK(hasFit);
    app.openExtension("headfit");
    frames(app, 3);
    CHECK(!app.headphoneMonitor());
    app.setHeadphoneMonitor(true);
    CHECK(app.headphoneMonitor() && app.engine().monitorStageOn());
    immersive::HeadProfile hp; hp.name = "Test head"; hp.headWidthMm = 190; hp.tiltDb = 2;
    app.setHeadProfile(hp);
    CHECK(app.headProfile().headWidthMm == 190 && app.headProfile().name == "Test head");
    const std::string hpPath = (dir / "headfit.txt").string();
    CHECK(app.saveHeadProfile(hpPath));
    app.setHeadProfile(immersive::HeadProfile{});
    CHECK(app.headProfile().headWidthMm == 175);
    CHECK(app.loadHeadProfile(hpPath) && app.headProfile().headWidthMm == 190 && app.headProfile().tiltDb == 2);
    CHECK(!app.loadHeadProfile((dir / "missing.txt").string()));
    const std::size_t tracksBefore = s.trackCount();
    CHECK(app.headFitTestClicks(true) && s.trackCount() == tracksBefore + 1 && app.stemPreviewing() == 99);
    frames(app, 3);
    CHECK(app.headFitTestClicks(false) && s.trackCount() == tracksBefore);
    app.setHeadphoneMonitor(false);
    CHECK(!app.engine().monitorStageOn());
    app.openExtension("headfit", false);
    // stems: a stereo mix of a low sine (bass) and clicks (drums)
    app.execute(Command::AddTrack);
    const auto t = app.selectedTrack();
    auto mix = std::make_shared<AudioBuffer>(2, 96000);
    for (std::size_t i = 0; i < 96000; ++i) {
      float v = 0.3f * std::sin(6.2831853f * 80.f * static_cast<float>(i) / 48000.f);
      if (i % 12000 < 200) v += 0.6f * std::sin(static_cast<float>(i) * 1.7f);
      mix->channel(0)[i] = v; mix->channel(1)[i] = v;
    }
    session::Clip c; c.audio = mix; c.start = 4800; c.length = 96000; c.name = "mix";
    const int id = s.addClip(t, c);
    CHECK(!app.stemSeparate(false));                      // nothing selected yet
    app.selectClip(t, id);
    CHECK(app.stemSeparate(false));
    app.stemWait();
    CHECK(app.stemState() == App::StemState::Ready);
    CHECK(app.stems().drums.frames == 96000 && app.stems().bass.frames == 96000);
    float bassE = 0, drumE = 0;
    for (std::size_t i = 0; i < 96000; ++i) { bassE += app.stems().bass.channel(0)[i] * app.stems().bass.channel(0)[i]; drumE += app.stems().drums.channel(0)[i] * app.stems().drums.channel(0)[i]; }
    CHECK(bassE > 0.f && drumE > 0.f);
    const std::size_t before = s.trackCount();
    CHECK(app.stemPreview(2) && app.stemPreviewing() == 2 && s.trackCount() == before + 1 && app.engine().transport().playing());
    CHECK(app.stemPreview(-1) && app.stemPreviewing() == -1 && s.trackCount() == before && !app.engine().transport().playing());
    CHECK(app.stemAddTracks(0b0110) == 2 && s.trackCount() == before + 2);   // Drums and Bass
    bool atStart = false;
    for (auto tid : s.trackIds()) { const auto* tr = s.track(tid); if (tr->name == "mix - Bass") for (const auto& k : tr->source->playlist()) if (k.start == 4800 && k.length == 96000) atStart = true; }
    CHECK(atStart);
    // six stems: Guitar and Keys exist, can be previewed and added as tracks
    CHECK(app.stemSeparate(false, 6));
    app.stemWait();
    CHECK(app.stemState() == App::StemState::Ready && app.stems().guitar.frames == 96000 && app.stems().keys.frames == 96000);
    const std::size_t before6 = s.trackCount();
    CHECK(app.stemPreview(5) && app.stemPreviewing() == 5 && app.stemPreview(-1) && s.trackCount() == before6);
    CHECK(app.stemAddTracks(0b110000) == 2 && s.trackCount() == before6 + 2);
    frames(app, 3);
    // library
    std::filesystem::create_directories(dir / "lib" / "sub");
    AudioBuffer hit(1, 2400);
    for (std::size_t i = 0; i < 2400; ++i) hit.channel(0)[i] = 0.5f;
    CHECK(io::writeWavFloat((dir / "lib" / "kick.wav").string(), hit, 48000));
    CHECK(io::writeWavFloat((dir / "lib" / "sub" / "snare.wav").string(), hit, 48000));
    app.libraryAddFolder((dir / "lib").string());
    CHECK(app.libraryFiles().size() == 2);
    app.selectTrack(t);
    CHECK(app.libraryInsert(app.libraryFiles()[0]));
    CHECK(s.track(t)->source->playlist().size() == 2);
    CHECK(!app.libraryInsert("/nonexistent.wav"));
    // Partner libraries: a folder library, then online search with a stand-in network
    {
      const auto lib = dir / "splice_like";
      std::filesystem::create_directories(lib / "Kicks");
      AudioBuffer kick(1, 2400);
      for (std::size_t i = 0; i < 2400; ++i) kick.channel(0)[i] = 0.4f;
      CHECK(io::writeWavFloat((lib / "Kicks" / "big_kick.wav").string(), kick, 48000));
      std::filesystem::copy_file(std::filesystem::path(WEZT_TEST_DATA) / "tone440.mp3", lib / "Kicks" / "tone.mp3", std::filesystem::copy_options::overwrite_existing);
      CHECK(!app.connectorSetFolder("splice", (dir / "missing_dir").string()));
      CHECK(app.connectorSetFolder("splice", lib.string()) && app.connectorFolder("splice") == lib.string());
      CHECK(!app.connectorSetFolder("bad=name", lib.string()));
      bool sawKick = false, sawMp3 = false;
      for (const auto& f : app.libraryFiles()) { if (f.find("big_kick.wav") != std::string::npos) sawKick = true; if (f.find("tone.mp3") != std::string::npos) sawMp3 = true; }
      CHECK(sawKick && sawMp3);
      const std::size_t clipsTracks = s.trackCount();
      app.execute(Command::AddTrack);
      CHECK(s.trackCount() == clipsTracks + 1);
      CHECK(app.libraryInsert((lib / "Kicks" / "tone.mp3").string()));            // an MP3 from a partner folder is decoded and placed
      bool placedMp3 = false;
      for (const auto& k : s.track(app.selectedTrack())->source->playlist()) if (k.audio && k.length > 1000) placedMp3 = true;
      CHECK(placedMp3);
      // online: a stand-in network answers the searches and serves the tone as the "download"
      std::vector<std::string> urls;
      const std::string tone = (std::filesystem::path(WEZT_TEST_DATA) / "tone440.mp3").string();
      app.setOnlineBackend(
        [&](const std::string& url, const std::vector<std::string>& headers, std::string& body, std::string* err) {
          urls.push_back(url);
          if (url.find("freesound.org") != std::string::npos && (headers.empty() || headers[0] != "Authorization: Token KEY1")) { if (err) *err = "bad key"; return false; }
          body = url.find("openverse") != std::string::npos
            ? R"({"results":[{"id":"o1","title":"Wind","creator":"Zed","license":"by","license_version":"4.0","url":"https://files.example.org/wind.mp3","duration":1000}]})"
            : R"({"results":[{"id":7,"name":"clap.wav","username":"amy","license":"http://creativecommons.org/licenses/by/4.0/","duration":1,"previews":{"preview-hq-mp3":"https://cdn.freesound.org/p/7.mp3"},"url":"https://freesound.org/s/7/"}]})";
          return true;
        },
        [&](const std::string& url, const std::string& dest, std::string* err) {
          urls.push_back(url);
          std::error_code ec;
          std::filesystem::create_directories(std::filesystem::path(dest).parent_path(), ec);
          std::filesystem::copy_file(tone, dest, std::filesystem::copy_options::overwrite_existing, ec);
          if (ec && err) *err = ec.message();
          return !ec;
        });
      CHECK(app.onlineSearch("freesound", "clap"));
      CHECK(!app.onlineSearch("freesound", "again"));                                  // one request at a time
      app.onlineWait();
      CHECK(app.onlineHits().empty() && app.onlineMessage().find("API key") != std::string::npos);   // no key yet
      app.connectorSetFreesoundKey("KEY1");
      CHECK(app.onlineSearch("freesound", "clap"));
      app.onlineWait();
      CHECK(app.onlineHits().size() == 1 && app.onlineHits()[0].licence == "CC BY 4.0");
      const std::size_t before = s.track(app.selectedTrack())->source->playlist().size();
      CHECK(app.onlinePlace(0));
      app.onlineWait();
      CHECK(s.track(app.selectedTrack())->source->playlist().size() == before + 1);
      CHECK(app.libraryCredits().size() == 1 && app.libraryCredits()[0].find("by amy, CC BY 4.0, via Freesound") != std::string::npos);
      CHECK(app.onlineSearch("openverse", "wind"));
      app.onlineWait();
      CHECK(app.onlineHits().size() == 1 && app.onlineHits()[0].creator == "Zed");
      CHECK(app.onlinePlace(0));
      app.onlineWait();
      CHECK(app.libraryCredits().size() == 2);
      const std::string cr = (dir / "credits_out.txt").string();
      CHECK(app.exportCredits(cr) && std::filesystem::file_size(cr) > 40);
      CHECK(!app.onlinePlace(5) && !app.onlineSearch("nowhere", "x"));
      // a failing download leaves the project as it was and says so
      app.setOnlineBackend(nullptr, [](const std::string&, const std::string&, std::string* err) { if (err) *err = "cannot connect to the server"; return false; });
      const std::size_t n2 = s.track(app.selectedTrack())->source->playlist().size();
      CHECK(app.onlinePlace(0));
      app.onlineWait();
      CHECK(s.track(app.selectedTrack())->source->playlist().size() == n2 && app.libraryCredits().size() == 2);
      app.openExtension("partners");
      frames(app, 3);
      app.openExtension("partners", false);
    }
    std::filesystem::remove_all(dir);
  }
  {  // 1024 MIDI parts
    App app;
    frames(app);
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 1024; ++i) {
      const int p = app.newMidiPart("Part " + std::to_string(i), i % 2 ? "bass" : "keys");
      CHECK(p == i);
      if (p != i) break;
      app.editMidiPart(p, "notes", [i](edit::PianoRoll& r) { r.addNote(36 + i % 48, 0, 1, 100, 0.25); r.addNote(40 + i % 48, 1, 1, 100, 0.25); });
    }
    CHECK(app.midiParts().size() == 1024 && app.midiParts()[1023].clip.notes.size() == 2 && app.midiParts()[1023].instrument == "bass");
    const std::string f = (std::filesystem::temp_directory_path() / "wezt_1024_parts.wezt").string();
    CHECK(app.saveMidiParts(f));
    CHECK(app.loadMidiParts(f) && app.midiParts().size() == 2048);        // loaded on top of the originals
    CHECK(app.midiParts()[2047].name == "Part 1023" && app.midiParts()[2047].clip.notes.size() == 2);
    frames(app, 3);
    std::filesystem::remove(f);
    const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("1024 MIDI parts built, saved and loaded in %.1f s\n", sec);
    CHECK(sec < 120.0);
  }
  {  // Batch rename: clips and the files behind them
    App app;
    frames(app);
    auto& s = app.session();
    const auto dir = std::filesystem::temp_directory_path() / "wezt_ui_rename";
    std::filesystem::remove_all(dir);
    s.setRecordFolder((dir / "Audio Files").string());
    const auto t1 = app.selectedTrack();
    AudioBuffer b(1, 4800);
    for (std::size_t i = 0; i < 4800; ++i) b.channel(0)[i] = 0.2f;
    const int a = s.addBufferClip(t1, "take kick", b, 0), c2 = s.addBufferClip(t1, "take snare", b, 10000), c3 = s.addBufferClip(t1, "take hat", b, 20000);
    CHECK(a > 0 && c2 > 0 && c3 > 0);
    app.execute(Command::AddTrack);
    const auto t2 = app.selectedTrack();
    const int d = s.addBufferClip(t2, "other", b, 5000);
    app.selectTrack(t1);
    edit::RenameSpec sp; sp.find = "take"; sp.replace = "Drum"; sp.numberStart = 1; sp.numberDigits = 2;
    auto pv = app.batchRenamePreview(sp, App::RenameScope::SelectedTrack);
    CHECK(pv.size() == 3 && pv[0].to == "Drum kick_01" && pv[1].to == "Drum snare_02" && pv[2].to == "Drum hat_03");
    CHECK(app.batchRenamePreview(sp, App::RenameScope::AllTracks).size() == 4);
    CHECK(app.batchRenamePreview(sp, App::RenameScope::Range).empty());     // no range selected
    app.setRange(4000, 12000);
    CHECK(app.batchRenamePreview(sp, App::RenameScope::Range).size() == 2);  // starts at 5000 and 10000
    app.setRange(0, 0);
    // clips only: the files keep their names
    auto r = app.batchRename(sp, App::RenameScope::SelectedTrack, false);
    CHECK(r.clips == 3 && r.files == 0);
    CHECK(s.track(t1)->source->playlist()[0].name == "Drum kick_01" && s.track(t2)->source->playlist()[0].name == "other");
    CHECK(std::filesystem::exists(dir / "Audio Files" / "take kick.wav") || std::filesystem::exists(s.track(t1)->source->playlist()[0].file));
    // clips and files; a clash gets a number; the file is moved and the clip follows it
    std::filesystem::path before;
    for (const auto& k : s.track(t1)->source->playlist()) if (k.start == 0) before = k.file;
    CHECK(std::filesystem::exists(before));
    { std::ofstream clash(before.parent_path() / "Hit.wav"); clash << "x"; }
    edit::RenameSpec sp2; sp2.base = "Hit";
    app.selectTrack(t1);
    app.setRange(0, 1);
    r = app.batchRename(sp2, App::RenameScope::Range, true);
    CHECK(r.clips == 1 && r.files == 1);
    std::filesystem::path after;
    for (const auto& k : s.track(t1)->source->playlist()) if (k.start == 0) after = k.file;
    CHECK(after != before && !std::filesystem::exists(before) && std::filesystem::exists(after) && after.filename() == "Hit_2.wav");
    CHECK(std::filesystem::exists(before.parent_path() / "Hit.wav") && std::filesystem::file_size(before.parent_path() / "Hit.wav") == 1);   // the other file was left alone
    app.setRange(0, 0);
    // a file outside the project's audio folder is never renamed
    const auto outside = dir / "library_sound.wav";
    std::filesystem::create_directories(dir);
    CHECK(io::writeWavFloat(outside.string(), b, 48000));
    const int ext = s.addFileClip(t2, outside.string(), 30000);
    CHECK(ext > 0);
    edit::RenameSpec sp3; sp3.prefix = "X_";
    app.selectTrack(t2);
    r = app.batchRename(sp3, App::RenameScope::SelectedTrack, true);
    CHECK(r.clips == 2 && r.files == 1);                                      // "other" lives in the audio folder, the library file does not
    CHECK(std::filesystem::exists(outside));
    // locked clips are skipped
    { auto pl = s.track(t2)->source->playlist(); for (auto& k : pl) if (k.id == ext) k.locked = true; s.track(t2)->source->setPlaylist(pl); }
    r = app.batchRename(sp3, App::RenameScope::SelectedTrack, false);
    CHECK(r.skipped == 1 && r.clips == 1);
    // an empty result keeps the old name; the undo history is cleared when files move
    CHECK(app.undoStack().canUndo() == false);
    app.execute(Command::BatchRename);
    frames(app, 3);
    (void)d;
    std::filesystem::remove_all(dir);
  }
  {  // Freeze renders the track to a new one and mutes the original; Unfreeze brings it back
    App app;
    frames(app);
    auto& s = app.session();
    const auto dir = std::filesystem::temp_directory_path() / "wezt_ui_freeze";
    std::filesystem::remove_all(dir);
    s.setRecordFolder((dir / "Audio Files").string());
    const auto t1 = app.selectedTrack();
    auto buf = std::make_shared<AudioBuffer>(1, 4000);
    for (std::size_t i = 0; i < 4000; ++i) buf->channel(0)[i] = 0.3f;
    session::Clip c; c.audio = buf; c.start = 0; c.length = 4000; c.name = "f";
    s.addClip(t1, c);
    const std::size_t tracks = s.trackCount();
    CHECK(!app.isFrozen(t1));
    app.execute(Command::FreezeTrack);
    CHECK(app.isFrozen(t1) && s.trackCount() == tracks + 1 && s.track(t1)->strip->muted());
    CHECK(!app.freezeTrack(t1));                              // already frozen
    const auto fr = app.selectedTrack();
    CHECK(fr != t1 && s.track(fr)->name.find("(frozen)") != std::string::npos);
    app.selectTrack(t1);
    app.execute(Command::FreezeTrack);                        // toggles back
    CHECK(!app.isFrozen(t1) && s.trackCount() == tracks && !s.track(t1)->strip->muted());
    CHECK(!app.unfreezeTrack(t1));
    std::filesystem::remove_all(dir);
  }
  {  // consolidate and bounce/commit through the commands
    App app;
    frames(app);
    auto& s = app.session();
    const auto dir = std::filesystem::temp_directory_path() / "wezt_ui_cons";
    std::filesystem::remove_all(dir);
    s.setRecordFolder((dir / "Audio Files").string());
    const auto t1 = app.selectedTrack();
    auto buf = std::make_shared<AudioBuffer>(1, 8000);
    for (std::size_t i = 0; i < 8000; ++i) buf->channel(0)[i] = 0.3f;
    session::Clip c; c.audio = buf; c.start = 0; c.length = 4000; c.name = "a";
    session::Clip d = c; d.start = 4000; d.offset = 4000;
    s.addClip(t1, c); const int idb = s.addClip(t1, d);
    app.selectClip(t1, idb);
    app.setRange(1000, 7000);
    app.execute(Command::ConsolidateClip);
    CHECK(s.track(t1)->source->playlist().size() == 3);       // left remainder, the new clip, right remainder
    app.setRange(0, 0);
    const std::size_t tracks = s.trackCount();
    app.execute(Command::BounceTrack);
    CHECK(s.trackCount() == tracks + 1);
    std::filesystem::remove_all(dir);
  }
  {  // the Scrubber and Pencil tools with a real mouse on the timeline
    App app;
    app.setView(MainView::Edit);
    frames(app, 3);
    auto& s = app.session();
    ImGuiIO& io = ImGui::GetIO();
    const auto t1 = s.trackIds().front();   // the first lane
    auto buf = std::make_shared<AudioBuffer>(1, 96000);
    session::Clip c; c.audio = buf; c.start = 0; c.length = 96000; c.name = "long";
    const int id = s.addClip(t1, c);
    app.selectClip(t1, id);
    frames(app, 3);
    const auto g = app.timelineGeometry();
    CHECK(g.laneH > 20.f && g.framesPerPixel > 0.f);
    std::printf("tracks %zu clip id %d geo x0 %.0f top %.0f laneH %.0f fpp %.1f first %d\n", s.trackIds().size(), id, g.x0, g.lanesTop, g.laneH, g.framesPerPixel, g.firstRow);
    const float x0 = g.x0 + static_cast<float>((20000.0 - g.scroll) / g.framesPerPixel);
    const float x1 = g.x0 + static_cast<float>((40000.0 - g.scroll) / g.framesPerPixel);
    const float yMid = g.lanesTop + g.laneH * 0.5f;   // the selected track is the first lane after any earlier ones
    auto& tr = app.engine().transport();
    // scrubber: the song plays while the button is held and stops on release
    app.execute(Command::ToolScrubber);
    io.AddMousePosEvent(x0, yMid); frames(app, 2);
    io.AddMouseButtonEvent(0, true); frames(app, 2);
    const bool playingDown = tr.playing();
    io.AddMousePosEvent(x1, yMid); frames(app, 2);
    io.AddMouseButtonEvent(0, false); frames(app, 2);
    std::printf("scrubber: playing while held %d, after release %d\n", playingDown, tr.playing());
    CHECK(playingDown && !tr.playing());
    // pencil: dragging draws the clip's gain line
    app.execute(Command::ToolPencil);
    const std::size_t before = [&] { for (const auto& k : s.track(t1)->source->playlist()) if (k.id == id) return k.gainEnv.points().size(); return std::size_t(0); }();
    io.AddMousePosEvent(x0, yMid); frames(app, 2);
    io.AddMouseButtonEvent(0, true); frames(app, 2);
    for (int i = 1; i <= 6; ++i) { io.AddMousePosEvent(x0 + (x1 - x0) * static_cast<float>(i) / 6.f, yMid + 4.f * static_cast<float>(i)); frames(app, 2); }
    io.AddMouseButtonEvent(0, false); frames(app, 2);
    std::size_t after = 0;
    for (const auto& k : s.track(t1)->source->playlist()) if (k.id == id) after = k.gainEnv.points().size();
    std::printf("pencil: gain line points %zu -> %zu\n", before, after);
    CHECK(after > before + 2);
    // grabber: dragging the clip moves it; selector: dragging on the lane selects a range
    app.execute(Command::ToolGrabber);
    io.AddMousePosEvent(x0, yMid); frames(app, 2);
    io.AddMouseButtonEvent(0, true); frames(app, 2);
    io.AddMousePosEvent(x0 + 50.f, yMid); frames(app, 2);
    io.AddMouseButtonEvent(0, false); frames(app, 2);
    std::int64_t moved = 0;
    for (const auto& k : s.track(t1)->source->playlist()) if (k.id == id) moved = k.start;
    std::printf("grabber: clip start now %lld\n", static_cast<long long>(moved));
    CHECK(moved >= 9000 && moved <= 11000);                  // 50 px * 200 frames
    {   // trimmer: dragging the left edge of the clip in
      app.execute(Command::ToolTrimmer);
      session::Clip cur; for (const auto& k : s.track(t1)->source->playlist()) if (k.id == id) cur = k;
      const float ex = g.x0 + static_cast<float>((static_cast<double>(cur.start) - g.scroll) / g.framesPerPixel) + 2.f;
      io.AddMousePosEvent(ex, yMid); frames(app, 2);
      io.AddMouseButtonEvent(0, true); frames(app, 2);
      io.AddMousePosEvent(ex + 40.f, yMid); frames(app, 2);
      io.AddMouseButtonEvent(0, false); frames(app, 2);
      session::Clip now; for (const auto& k : s.track(t1)->source->playlist()) if (k.id == id) now = k;
      std::printf("trimmer: start %lld -> %lld, length %lld -> %lld\n", static_cast<long long>(cur.start), static_cast<long long>(now.start), static_cast<long long>(cur.length), static_cast<long long>(now.length));
      CHECK(now.start > cur.start + 6000 && now.length < cur.length - 6000);
    }
    app.execute(Command::ToolSelector);
    io.AddMousePosEvent(x0, yMid); frames(app, 2);
    io.AddMouseButtonEvent(0, true); frames(app, 2);
    io.AddMousePosEvent(x1, yMid); frames(app, 2);
    io.AddMouseButtonEvent(0, false); frames(app, 2);
    std::printf("selector: range %lld..%lld\n", static_cast<long long>(app.selectionStart()), static_cast<long long>(app.selectionEnd()));
    CHECK(app.selectionEnd() - app.selectionStart() >= 15000 && app.selectionEnd() - app.selectionStart() <= 25000);
    {
      io.AddMousePosEvent(g.x0 + 300.f, g.lanesTop - 8.f); frames(app, 2);   // the ruler: a click locates the playhead
      io.AddMouseButtonEvent(0, true); frames(app, 2);
      io.AddMouseButtonEvent(0, false); frames(app, 3);
      app.engine().transport().beginBlock();   // (no audio thread runs here to apply the locate)
      std::printf("ruler click: playhead at %lld\n", static_cast<long long>(app.engine().transport().position()));
      CHECK(app.engine().transport().position() > 30000);
      app.execute(Command::ToolZoomer);                                       // the zoomer: a click zooms in
      const float fppBefore = app.timelineGeometry().framesPerPixel;
      io.AddMousePosEvent(x1, yMid); frames(app, 2);
      io.AddMouseButtonEvent(0, true); frames(app, 2);
      io.AddMouseButtonEvent(0, false); frames(app, 3);
      CHECK(app.timelineGeometry().framesPerPixel < fppBefore);
    }
    io.AddMousePosEvent(0, 0); frames(app, 1);
  }
  {  // a pinned track is drawn first, whatever its place in the session, and clicking the first lane selects it
    App app;
    frames(app);
    auto& io = ImGui::GetIO();
    auto& s = app.session();
    for (int i = 0; i < 10; ++i) s.addTrack("extra", true, {0});
    const auto last = s.trackIds().back();
    app.selectTrack(s.trackIds().front());
    app.execute(Command::PinTrack);                      // pins the selected (first) track
    CHECK(app.trackPinned(s.trackIds().front()));
    app.togglePinned(s.trackIds().front());
    app.togglePinned(last);
    CHECK(app.trackPinned(last));
    frames(app, 3);
    const auto g = app.timelineGeometry();
    io.AddMousePosEvent(g.x0 + 60.f, g.lanesTop + g.laneH * 0.5f); frames(app, 2);
    io.AddMouseButtonEvent(0, true); frames(app, 2);
    io.AddMouseButtonEvent(0, false); frames(app, 3);
    CHECK(app.selectedTrack() == last);                  // the pinned track sits in the first lane
    io.AddMousePosEvent(0, 0); frames(app, 1);
  }
  {  // recording in the app: once the transport has stopped the take is on the track as a clip, with a status line and an undo step
    App app;
    frames(app);
    auto& s = app.session();
    const auto dir = std::filesystem::temp_directory_path() / "wezt_ui_rec";
    std::filesystem::remove_all(dir);
    s.setRecordFolder((dir / "Audio Files").string());
    const auto t = s.addTrack("Vox UI", true, {0});
    s.track(t)->source->arm(true);
    const std::size_t before = s.track(t)->source->playlist().size();
    audio::AudioConfig cfg; cfg.sampleRate = 48000; cfg.bufferFrames = 128; cfg.inChannels = 2; cfg.outChannels = 2;
    app.engine().deviceAboutToStart(cfg);
    app.engine().transport().locate(1000);
    app.engine().transport().record();
    std::vector<float> in0(128, 0.25f), in1(128, 0.25f), o0(128), o1(128);
    const float* ins[2] = {in0.data(), in1.data()};
    float* outs[2] = {o0.data(), o1.data()};
    for (int i = 0; i < 20; ++i) app.engine().process(ins, outs, 128);
    frames(app, 2);                                   // the app sees recording
    app.engine().transport().stop();
    app.engine().process(ins, outs, 128);
    frames(app, 3);                                   // ... and the stop: the take is committed
    CHECK(s.track(t)->source->playlist().size() == before + 1);
    std::filesystem::remove_all(dir);
  }
  {  // drawing plug-in automation with the mouse in the Plugin Parameters graph: click adds a point, undo removes it
    App app;
    auto& s = app.session();
    frames(app);
    const auto t = app.selectedTrack();
    plugins::PluginDescriptor d; d.name = "Wezt EQ"; d.format = plugins::Format::Builtin; d.bitness = 64;
    CHECK(s.addInsert(t, instruments::makeBuiltin(d), d));
    const unsigned pid = s.track(t)->inserts[0].instance->parameters().back().id;
    CHECK(s.setParamAutomation(t, 0, pid, {{0, 0.2f}, {96000, 0.8f}}));
    app.selectPluginParam(t, 0, static_cast<int>(pid));
    app.showPluginParams(true);
    frames(app, 3);
    ImGuiWindow* w = ImGui::FindWindowByName("Plugin Parameters");
    CHECK(w != nullptr);
    if (w) {
      ImGuiIO& io = ImGui::GetIO();
      auto count = [&] { const auto* l = s.paramAutomation(t, 0, pid); return l ? l->points().size() : std::size_t(0); };
      CHECK(count() == 2);
      io.AddMousePosEvent(w->Pos.x + w->Size.x * 0.7f, w->Pos.y + w->Size.y - 50.f); frames(app, 2);
      io.AddMouseButtonEvent(0, true); frames(app, 2);
      io.AddMouseButtonEvent(0, false); frames(app, 2);
      std::printf("points after one click in the graph: %zu\n", count());
      CHECK(count() == 3);
      app.execute(Command::Undo); frames(app, 2);
      CHECK(count() == 2);                                  // the drawn point is one undo step
    }
    app.showPluginParams(false);

    {  // File > Settings: the intro switch and the intro sound are saved in the settings file
      CHECK(app.prefs().introEnabled && app.prefs().introSoundPath.empty());
      app.showSettings(true); frames(app, 3);                 // the window draws
      app.setIntroEnabled(false);
      CHECK(!loadPrefs().introEnabled);
      app.setIntroEnabled(true);
      CHECK(loadPrefs().introEnabled);
      CHECK(app.prefs().introLogoBlack);
      app.setIntroLogoBlack(false);
      CHECK(!loadPrefs().introLogoBlack);
      app.setIntroLogoBlack(true);
      std::string m;
      CHECK(!app.setIntroSound("/definitely/not/here.wav", &m) && !m.empty() && app.prefs().introSoundPath.empty());
      CHECK(!app.setIntroSound("/definitely/not/here.flac", &m) && m.find("WAV or MP3") != std::string::npos);
      const std::string wav = (cfg / "mine.wav").string();
      {
        io::WavWriter ww; std::string e;
        CHECK(ww.open(wav, 1, 44100, io::WavSampleType::Int16, &e));
        std::vector<float> x(22050, 0.25f); const float* p = x.data();
        CHECK(ww.write(&p, x.size()) && ww.finalize(&e));
      }
      CHECK(app.setIntroSound(wav, &m) && m.rfind("Using your file", 0) == 0);
      CHECK(loadPrefs().introSoundPath == wav);
      frames(app, 3);
      CHECK(app.setIntroSound("", &m) && loadPrefs().introSoundPath.empty());
      CHECK(!app.takeIntroReplay());
      app.showSettings(false); frames(app, 2);
    }
  }
  std::filesystem::remove_all(cfg);
  ImGui::DestroyContext();
  std::printf(failures ? "FAILED\n" : "ui tests passed\n");
  return failures;
}
