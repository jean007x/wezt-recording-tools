#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "io/wav.h"
#include "mcp/server.h"
#include "voice/singing.h"
#include "util/json.h"

using wezt::json::Value;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static Value rpc(wezt::mcp::Server& s, const std::string& line) {
  Value v; const std::string r = s.handle(line);
  if (r.empty()) return Value::null();
  std::string e; CHECK(wezt::json::parse(r, v, &e));
  return v;
}
static std::string call(wezt::mcp::Server& s, const std::string& tool, const std::string& args, bool* isErr = nullptr) {
  Value v = rpc(s, "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"tools/call\",\"params\":{\"name\":\"" + tool + "\",\"arguments\":" + args + "}}");
  const Value* r = v.get("result");
  if (!r) return "<no result>";
  if (isErr) *isErr = r->getBool("isError");
  const Value* c = r->get("content");
  return c && !c->items().empty() ? c->items()[0].getString("text") : "";
}

int main() {
  namespace fs = std::filesystem;
  const std::string dir = (fs::temp_directory_path() / "wezt_mcp_test").string();
  fs::remove_all(dir);
  wezt::mcp::Server s(dir, 22050.0);

  Value v = rpc(s, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2024-11-05\"}}");
  CHECK(v.get("result") && v.get("result")->get("serverInfo"));
  CHECK(s.handle("{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}").empty());
  v = rpc(s, "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}");
  CHECK(v.get("result") && v.get("result")->get("tools")->items().size() >= 15);
  v = rpc(s, "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"nope\"}");
  CHECK(v.get("error") != nullptr);
  v = rpc(s, "not json");
  CHECK(v.get("error") != nullptr);

  bool err = false;
  std::string t = call(s, "suggest_chords", "{\"key\":\"A minor\",\"style\":\"pop\",\"mood\":\"sad\",\"bars\":4}", &err);
  CHECK(!err && t.find('|') != std::string::npos);
  call(s, "suggest_chords", "{\"key\":\"H# lydian9\"}", &err); CHECK(err);

  t = call(s, "compose_song", "{\"title\":\"Test\",\"key\":\"A minor\",\"style\":\"lofi\",\"mood\":\"chill\",\"bpm\":90,\"seed\":3,"
                              "\"sections\":[{\"name\":\"Verse\",\"kind\":\"verse\",\"bars\":4},{\"name\":\"Chorus\",\"kind\":\"chorus\",\"bars\":4}]}", &err);
  CHECK(!err);
  t = call(s, "get_state", "{}"); CHECK(t.find("Drums") != std::string::npos && t.find("Bass") != std::string::npos);
  t = call(s, "analyze_mix", "{}", &err); CHECK(!err);
  t = call(s, "sidechain", "{\"key_track\":\"Drums\",\"target_track\":\"Bass\"}", &err); CHECK(!err);
  t = call(s, "add_part", "{\"kind\":\"pad\",\"mood\":\"dreamy\",\"bars\":4,\"name\":\"Dreamy Pad\"}", &err); CHECK(!err);
  t = call(s, "set_track", "{\"track\":\"Dreamy Pad\",\"gain_db\":-6}", &err); CHECK(!err);
  t = call(s, "master", "{\"target\":\"streaming\",\"output\":\"out/master.wav\"}", &err); CHECK(!err);
  CHECK(fs::exists(fs::path(dir) / "out" / "master.wav"));
  call(s, "master", "{\"output\":\"../escape.wav\"}", &err); CHECK(err);
  call(s, "master", "{\"output\":\"/etc/escape.wav\"}", &err); CHECK(err);
  call(s, "add_audio_file", "{\"path\":\"/etc/passwd\"}", &err); CHECK(err);
  t = call(s, "stretch_audio", "{\"track\":\"Bass\",\"ratio\":1.25,\"mode\":\"polyphonic\"}", &err); CHECK(!err);
  call(s, "stretch_audio", "{\"track\":\"Bass\",\"ratio\":9}", &err); CHECK(err);
  call(s, "stretch_audio", "{\"track\":\"Nope\",\"ratio\":1.2}", &err); CHECK(err);
  t = call(s, "pitch_audio", "{\"track\":\"Keys\",\"semitones\":2,\"mode\":\"rhythmic\"}", &err); CHECK(!err);
  {  // Pitch Editor and interchange tools
    call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"note\":1,\"semitones\":1}]}", &err); CHECK(err);   // not analyzed yet
    call(s, "analyze_pitch_notes", "{\"track\":\"Nope\"}", &err); CHECK(err);
    call(s, "analyze_pitch_notes", "{\"track\":\"Melody\",\"clip\":99}", &err); CHECK(err);
    t = call(s, "analyze_pitch_notes", "{\"track\":\"Melody\"}", &err);   // a synth melody: notes or an honest "none found"
    if (!err && t.find("Found") != std::string::npos) {
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"note\":9999,\"semitones\":1}]}", &err); CHECK(err);
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"snap_key\":\"H# nonsense\"}", &err); CHECK(err);
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[]}", &err); CHECK(err);   // nothing to do
      t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"note\":1,\"semitones\":2}],\"preview\":true}", &err);
      CHECK(!err && t.find("note,start_s") != std::string::npos && t.find("nothing was changed") != std::string::npos);
      { std::ofstream c(fs::path(dir) / "out" / "e.csv"); c << t.substr(t.find("note,start_s")); }
      t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits_csv\":\"out/e.csv\",\"preview\":true}", &err);
      CHECK(!err && t.find("1 edited") != std::string::npos);                       // the saved list reads back
      t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"from_s\":0,\"semitones\":1}],\"preview\":true}", &err);
      CHECK(!err && t.find("yes") != std::string::npos);                              // every note from 0 s on
      t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"min_note\":\"C0\",\"semitones\":-12}],\"preview\":true}", &err);
      CHECK(!err && t.find("yes") != std::string::npos);                              // every note above C0
      t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"min_note\":0,\"max_note\":\"G9\",\"from_s\":0,\"semitones\":-12}],\"preview\":true}", &err); CHECK(!err);   // time and pitch together
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"min_note\":\"G9\",\"semitones\":1}],\"preview\":true}", &err); CHECK(err);   // nothing that high
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"min_note\":\"C5\",\"max_note\":\"C4\",\"semitones\":1}],\"preview\":true}", &err); CHECK(err);
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"min_note\":\"banana\",\"semitones\":1}],\"preview\":true}", &err); CHECK(err);
      t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"edited\":false,\"semitones\":-12}],\"preview\":true}", &err);
      CHECK(!err && t.find("yes") != std::string::npos);                              // every untouched note
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"edited\":true,\"semitones\":1}],\"preview\":true}", &err); CHECK(err);   // nothing is edited yet, no snap
      t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"snap_semitones\":true,\"snap_strength\":1,\"edits\":[{\"note\":1,\"semitones\":1},{\"edited\":true,\"gain_db\":-2}],\"preview\":true}", &err); CHECK(!err);   // later edit sees note 1 as edited
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"edited\":\"yes\",\"semitones\":1}],\"preview\":true}", &err); CHECK(err);
      t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"except\":[1],\"semitones\":1}],\"preview\":true}", &err);
      CHECK(!err && t.find("1,0.") != std::string::npos);                              // everything except note 1
      if (!err) { const auto row1 = t.find("\n1,"); CHECK(row1 != std::string::npos && t.substr(row1, t.find('\n', row1 + 1) - row1).find(",no") != std::string::npos); }
      t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"notes\":[1,1],\"semitones\":1}],\"preview\":true}", &err); CHECK(!err);   // duplicates are fine
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"notes\":[1,9999],\"semitones\":1}],\"preview\":true}", &err); CHECK(err);
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"except\":[9999],\"semitones\":1}],\"preview\":true}", &err); CHECK(err);
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"notes\":\"1\",\"semitones\":1}],\"preview\":true}", &err); CHECK(err);
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"notes\":[1],\"except\":[1],\"semitones\":1}],\"preview\":true}", &err); CHECK(err);   // nothing left
      {  // Claude saves a selection
        t = call(s, "analyze_pitch_notes", "{\"track\":\"Melody\"}", &err);
        t = call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"high notes\",\"min_note\":\"C0\",\"except\":[1]}", &err);
        CHECK(!err && t.find("Saved") != std::string::npos && t.find("31 of 32") != std::string::npos);
        t = call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"high notes\",\"notes\":[2,3]}", &err);
        CHECK(!err && t.find("Replaced") != std::string::npos && t.find("2 of 32") != std::string::npos);
        t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"selection\":\"high notes\",\"semitones\":1}],\"preview\":true}", &err);
        CHECK(!err && t.find("2 edited") != std::string::npos);                                 // the saved name drives an edit
        call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"x\"}", &err); CHECK(err);                  // no selector given
        call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"notes\":[1]}", &err); CHECK(err);                     // no name
        call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"x\",\"notes\":[999]}", &err); CHECK(err);
        call(s, "save_pitch_selection", "{\"track\":\"Nope\",\"name\":\"x\",\"notes\":[1]}", &err); CHECK(err);
        t = call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"high notes\",\"delete\":true}", &err); CHECK(!err && t.find("Removed") != std::string::npos);
        call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"high notes\",\"delete\":true}", &err); CHECK(err);   // already gone
      }
      {  // rename and reorder through Claude's tool; the preview CSV shows each note's selections
        call(s, "analyze_pitch_notes", "{\"track\":\"Melody\"}", &err);
        call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"zz\",\"notes\":[1]}", &err); CHECK(!err);
        call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"aa\",\"notes\":[2]}", &err); CHECK(!err);
        t = call(s, "organize_pitch_selection", "{\"track\":\"Melody\",\"name\":\"aa\",\"new_name\":\"bb\",\"position\":1}", &err);
        CHECK(!err && t.find("\"bb\", \"zz\"") != std::string::npos);                    // renamed and moved first
        t = call(s, "list_pitch_selections", "{}", &err);
        CHECK(!err && t.find("\"bb\"") != std::string::npos && t.find("\"zz\"") != std::string::npos && t.find("note(s)") != std::string::npos);
        call(s, "list_pitch_selections", "{\"track\":\"Nope\"}", &err); CHECK(err);
        t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"semitones\":1,\"notes\":[1,2]}],\"preview\":true}", &err);
        CHECK(!err && t.find(",selection\n") != std::string::npos && t.find(",zz\n") != std::string::npos && t.find(",bb\n") != std::string::npos);
        call(s, "organize_pitch_selection", "{\"track\":\"Melody\",\"name\":\"bb\",\"new_name\":\"zz\"}", &err); CHECK(err);   // taken
        call(s, "organize_pitch_selection", "{\"track\":\"Melody\",\"name\":\"nope\",\"position\":1}", &err); CHECK(err);
        call(s, "organize_pitch_selection", "{\"track\":\"Melody\",\"name\":\"bb\"}", &err); CHECK(err);                          // nothing to do
        call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"zz\",\"delete\":true}", &err);
        call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"bb\",\"delete\":true}", &err);
      }
      {  // selections from a CSV, and copying between clips
        call(s, "analyze_pitch_notes", "{\"track\":\"Melody\"}", &err);
        call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"grp\",\"notes\":[1,2]}", &err); CHECK(!err);
        t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"semitones\":1,\"notes\":[1]}],\"preview\":true}", &err);
        const std::string csvText = t.substr(t.find("note,start_s"));
        { std::ofstream c(fs::path(dir) / "out" / "grp.csv"); c << csvText; }
        call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"grp\",\"delete\":true}", &err); CHECK(!err);
        t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits_csv\":\"out/grp.csv\",\"import_selections\":true,\"preview\":true}", &err);
        CHECK(!err && t.find("It would also add") != std::string::npos);        // preview adds nothing
        call(s, "analyze_pitch_notes", "{\"track\":\"Melody\"}", &err);
        call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"import_selections\":true,\"edits\":[{\"notes\":[1],\"semitones\":1}],\"preview\":true}", &err); CHECK(err);   // needs edits_csv
        call(s, "copy_pitch_selection", "{\"track\":\"Melody\",\"name\":\"nope\",\"to_clip\":1}", &err); CHECK(err);
        call(s, "copy_pitch_selection", "{\"track\":\"Melody\",\"name\":\"nope\",\"to_clip\":99}", &err); CHECK(err);
        call(s, "copy_pitch_selection", "{\"track\":\"Nope\",\"name\":\"x\",\"to_clip\":1}", &err); CHECK(err);
      }
      {  // copy a selection to a second clip that plays the same audio from a later point of the file, and check it lands on the same notes
        const auto ids = s.session().trackIds();
        wezt::session::TrackId mel = -1;
        for (auto id : ids) if (s.session().track(id)->name == "Melody") mel = id;
        const auto pl = s.session().track(mel)->source->playlist();
        CHECK(mel >= 0 && !pl.empty() && pl[0].audio);
        if (mel >= 0 && !pl.empty() && pl[0].audio) {
          const std::int64_t cut = 10000;                                    // frames of the file the second clip leaves out
          auto take = pl[0];
          take.noteSets.clear(); take.noteSetOrder.clear();
          take.offset = pl[0].offset + cut; take.start = pl[0].start + cut; take.length = pl[0].length - cut;   // same place on the timeline
          const auto tk = s.session().addTrack("Take2");
          const int cid = s.session().addClip(tk, take);
          CHECK(cid >= 0);
          call(s, "analyze_pitch_notes", "{\"track\":\"Melody\"}", &err);
          t = call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"mid\",\"notes\":[5,6]}", &err); CHECK(!err);
          auto rowsOf = [&](const std::string& csv) { std::vector<std::pair<double, std::string>> r; std::istringstream in(csv); std::string ln; std::getline(in, ln);
            while (std::getline(in, ln)) { if (ln.find(",yes,") == std::string::npos && ln.find(",yes") != ln.size() - 4) continue; r.emplace_back(std::strtod(ln.substr(ln.find(',') + 1).c_str(), nullptr), ln); } return r; };
          t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"selection\":\"mid\",\"semitones\":1}],\"preview\":true}", &err);
          CHECK(!err);
          const auto orig = rowsOf(t.substr(t.find("note,start_s")));
          CHECK(orig.size() == 2);
          call(s, "copy_pitch_selection", "{\"track\":\"Melody\",\"name\":\"mid\",\"to_track\":\"Take2\",\"to_clip\":1}", &err);
          CHECK(!err);
          call(s, "copy_pitch_selection", "{\"track\":\"Melody\",\"name\":\"mid\",\"to_track\":\"Take2\",\"to_clip\":1}", &err); CHECK(err);                       // name now taken there
          call(s, "copy_pitch_selection", "{\"track\":\"Melody\",\"name\":\"mid\",\"to_track\":\"Melody\",\"to_clip\":1,\"new_name\":\"x\"}", &err); CHECK(err);   // the same clip
          call(s, "analyze_pitch_notes", "{\"track\":\"Take2\"}", &err); CHECK(!err);
          t = call(s, "edit_pitch_notes", "{\"track\":\"Take2\",\"edits\":[{\"selection\":\"mid\",\"semitones\":1}],\"preview\":true}", &err);
          CHECK(!err);
          const auto copied = rowsOf(t.substr(t.find("note,start_s")));
          CHECK(copied.size() == 2);
          if (copied.size() == 2 && orig.size() == 2)   // times are from each clip's start: the second clip starts `cut` frames later, so its notes are earlier by that much
            for (int i = 0; i < 2; ++i) CHECK(std::fabs((orig[static_cast<std::size_t>(i)].first - cut / 22050.0) - copied[static_cast<std::size_t>(i)].first) < 0.06);
          s.session().removeTrack(tk);
          call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"mid\",\"delete\":true}", &err);
        }
      }
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"selection\":\"nothing\",\"semitones\":1}],\"preview\":true}", &err); CHECK(err);   // no such selection
      {  // a selection saved on the clip (as the editor does) picks its notes
        const auto tid = s.session().trackIds();
        for (auto id : tid) if (s.session().track(id)->name == "Melody") {
          const auto pl = s.session().track(id)->source->playlist();
          if (!pl.empty()) s.session().setClipNoteSet(id, pl[0].id, "first notes", {{pl[0].offset, pl[0].offset + 20000}});
        }
        t = call(s, "analyze_pitch_notes", "{\"track\":\"Melody\"}", &err);
        CHECK(!err && t.find("Saved selections") != std::string::npos && t.find("first notes") != std::string::npos);
        t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"selection\":\"first notes\",\"semitones\":1}],\"preview\":true}", &err);
        CHECK(!err && t.find("yes") != std::string::npos);
        call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"selection\":\"first notes\",\"except\":[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32],\"semitones\":1}],\"preview\":true}", &err); CHECK(err);
        call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"selection\":5,\"semitones\":1}],\"preview\":true}", &err); CHECK(err);
      }
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"from_s\":900,\"semitones\":1}],\"preview\":true}", &err); CHECK(err);   // no note there
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"from_s\":2,\"to_s\":1,\"semitones\":1}],\"preview\":true}", &err); CHECK(err);
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"semitones\":1}],\"preview\":true}", &err); CHECK(err);                  // neither note nor range
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits_csv\":\"out/nope.csv\"}", &err); CHECK(err);
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits_csv\":\"out/s.otio\"}", &err); CHECK(err);   // wrong kind of file
      t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"note\":1,\"semitones\":2,\"gain_db\":-3}],\"snap_key\":\"A minor\",\"snap_strength\":0.5}", &err);
      CHECK(!err);
      call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"note\":1,\"semitones\":2}]}", &err); CHECK(err);   // must analyze again
    }
    {   // the real edit with a list that names a group: the group lands on the clip and moves with the new file (the clip was edited above, so write a list for the current analysis)
      call(s, "analyze_pitch_notes", "{\"track\":\"Melody\"}", &err);
      call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"grp\",\"notes\":[1,2]}", &err); CHECK(!err);
      t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits\":[{\"semitones\":1,\"notes\":[1]}],\"preview\":true}", &err);
      { std::ofstream c(fs::path(dir) / "out" / "grp.csv"); c << t.substr(t.find("note,start_s")); }
      call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"grp\",\"delete\":true}", &err); CHECK(!err);
      t = call(s, "edit_pitch_notes", "{\"track\":\"Melody\",\"edits_csv\":\"out/grp.csv\",\"import_selections\":true}", &err);
      
      CHECK(!err && t.find("added") != std::string::npos && t.find("0 added") == std::string::npos);
      t = call(s, "analyze_pitch_notes", "{\"track\":\"Melody\"}", &err);
      CHECK(!err && t.find("\"grp\"") != std::string::npos);
      call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"grp\",\"delete\":true}", &err); CHECK(!err);
    }
    call(s, "save_pitch_selection", "{\"track\":\"Melody\",\"name\":\"xport\",\"notes\":[1,2]}", &err); CHECK(!err);   // travels in the OTIO clip metadata
    t = call(s, "export_timeline", "{\"format\":\"otio\",\"file\":\"out/s.otio\"}", &err); CHECK(!err);
    CHECK(fs::exists(fs::path(dir) / "out" / "s.otio"));
    { std::ifstream f(fs::path(dir) / "out" / "s.otio"); const std::string j((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); CHECK(j.find("\"xport\"") != std::string::npos && j.find("\"selections\"") != std::string::npos); }
    t = call(s, "export_timeline", "{\"format\":\"edl\",\"file\":\"out/s.edl\",\"track\":\"Bass\",\"fps\":30}", &err); CHECK(!err);
    CHECK(fs::exists(fs::path(dir) / "out" / "s.edl"));
    call(s, "export_timeline", "{\"format\":\"edl\",\"file\":\"out/x.edl\"}", &err); CHECK(err);           // needs a track
    call(s, "export_timeline", "{\"format\":\"edl\",\"file\":\"out/x.edl\",\"track\":\"Bass\",\"fps\":23}", &err); CHECK(err);
    call(s, "export_timeline", "{\"format\":\"mp3\",\"file\":\"out/x.mp3\"}", &err); CHECK(err);
    call(s, "export_timeline", "{\"format\":\"otio\",\"file\":\"../escape.otio\"}", &err); CHECK(err);
    const std::string before = call(s, "get_state", "{}");
    t = call(s, "import_timeline", "{\"format\":\"otio\",\"file\":\"out/s.otio\"}", &err); if (err) std::printf("import: %s\n", t.c_str()); CHECK(!err && t.find("Added") != std::string::npos);
    CHECK(call(s, "get_state", "{}").size() > before.size());
    { const std::string ls = call(s, "list_pitch_selections", "{}"); const auto p1 = ls.find("\"xport\""); CHECK(p1 != std::string::npos && ls.find("\"xport\"", p1 + 1) != std::string::npos); }   // the imported clip got its selection back
    t = call(s, "import_timeline", "{\"format\":\"edl\",\"file\":\"out/s.edl\",\"fps\":30}", &err); CHECK(!err);
    call(s, "import_timeline", "{\"format\":\"otio\",\"file\":\"out/missing.otio\"}", &err); CHECK(err);
    call(s, "import_timeline", "{\"format\":\"otio\",\"file\":\"/etc/passwd\"}", &err); CHECK(err);
    { std::ofstream bad(fs::path(dir) / "out" / "bad.otio"); bad << "not json"; }
    call(s, "import_timeline", "{\"format\":\"otio\",\"file\":\"out/bad.otio\"}", &err); CHECK(err);
  }
  call(s, "train_voice_model", "{\"tracks\":[\"Melody\"],\"name\":\"x\",\"consent\":false}", &err); CHECK(err);   // refuses without consent
  call(s, "train_voice_model", "{\"tracks\":[\"Melody\"],\"name\":\"x\",\"consent\":true}", &err);    // a synth melody is long enough to train on (it is not a voice, but the model does not know)
  t = call(s, "list_voice_models", "{}", &err); CHECK(!err && (t.find("x") != std::string::npos || t.find("No voice models") != std::string::npos || t.find("Voice models: none") != std::string::npos));
  call(s, "convert_voice", "{\"track\":\"Melody\",\"model\":\"missing\"}", &err); CHECK(err);
  call(s, "make_choir", "{\"track\":\"Melody\",\"key\":\"A minor\"}", &err);   // synth melody: either result is fine, it must not crash
  call(s, "fit_vocal", "{\"track\":\"Nope\"}", &err); CHECK(err);
  {  // the voice-bank path end to end: held vowels in the work folder -> tracks -> bank -> sung line
    namespace v = wezt::voice;
    for (const char* vw : {"ah", "ee", "oo"}) {
      v::SingParams sp; sp.bpm = 120; sp.sampleRate = 22050; sp.humanize = 0; sp.vibratoCents = 0; sp.fitRange = false; sp.voice = v::VoiceType::Tenor; sp.room = 0;
      wezt::music::MidiClip c; wezt::music::Note n; n.start = 0; n.length = 5; n.pitch = 57; n.velocity = 90; c.notes.push_back(n);
      auto r = v::sing(std::string("la[") + vw + "]", c, sp); CHECK(r.ok);
      wezt::io::writeWavFloat((fs::path(dir) / (std::string("take_") + vw + ".wav")).string(), r.audio, 22050);
      call(s, "add_audio_file", std::string("{\"path\":\"") + (fs::path(dir) / (std::string("take_") + vw + ".wav")).generic_string() + "\",\"track_name\":\"Take " + vw + "\"}", &err); CHECK(!err);
    }
    t = call(s, "build_voice_bank", "{\"recordings\":[{\"vowel\":\"ah\",\"track\":\"Take ah\"},{\"vowel\":\"ee\",\"track\":\"Take ee\"},{\"vowel\":\"oo\",\"track\":\"Take oo\"}],\"name\":\"me\",\"owner\":\"tester\",\"consent\":true}", &err);
    CHECK(!err); if (err) std::printf("BANK: %s\n", t.c_str());
    CHECK(fs::exists(fs::path(dir) / "audio" / "voices" / "me.wvb"));
    {  // a consonant: "sah" recorded on a track; the bank gets an "s" and singing says so
      v::SingParams sp; sp.bpm = 120; sp.sampleRate = 22050; sp.humanize = 0; sp.vibratoCents = 0; sp.fitRange = false; sp.voice = v::VoiceType::Tenor; sp.room = 0;
      wezt::music::MidiClip c; wezt::music::Note n; n.start = 0.2; n.length = 5; n.pitch = 57; n.velocity = 90; c.notes.push_back(n);
      auto r = v::sing("sa[ah]", c, sp); CHECK(r.ok);
      const std::string f = (fs::path(dir) / "take_sah.wav").generic_string();   // forward slashes: the path goes into JSON
      wezt::io::writeWavFloat(f, r.audio, 22050);
      call(s, "add_audio_file", "{\"path\":\"" + f + "\",\"track_name\":\"Take sah\"}", &err); CHECK(!err);
      t = call(s, "build_voice_bank", "{\"recordings\":[{\"vowel\":\"ah\",\"track\":\"Take ah\"},{\"vowel\":\"s\",\"track\":\"Take sah\"}],\"name\":\"me2\",\"owner\":\"tester\",\"consent\":true}", &err);
      CHECK(!err); if (err) std::printf("BANK2: %s\n", t.c_str());
      CHECK(t.find("1 consonant") != std::string::npos);
      t = call(s, "sing_lyrics", "{\"lyrics\":\"sa sa\",\"voice_bank\":\"me2\"}", &err); CHECK(!err);
      CHECK(t.find("Consonants: 2 from your recordings") != std::string::npos || t.find("Consonants: 1 from your recordings") != std::string::npos);
      // a recording with no consonant in front of the vowel is refused for a voiceless consonant
      call(s, "build_voice_bank", "{\"recordings\":[{\"vowel\":\"s\",\"track\":\"Take ah\"}],\"name\":\"bad\",\"consent\":true}", &err); CHECK(err);
    }
    {  // one recording of several sounds: split it, then name the takes
      std::vector<float> rec(static_cast<std::size_t>(22050 * 0.4), 0.0f);
      for (const char* vw : {"ah", "ee"}) {
        v::SingParams sp; sp.bpm = 120; sp.sampleRate = 22050; sp.humanize = 0; sp.vibratoCents = 0; sp.fitRange = false; sp.voice = v::VoiceType::Tenor; sp.room = 0;
        wezt::music::MidiClip c; wezt::music::Note n; n.start = 0; n.length = 3; n.pitch = 55; n.velocity = 90; c.notes.push_back(n);
        auto r = v::sing(std::string("la[") + vw + "]", c, sp); CHECK(r.ok);
        rec.insert(rec.end(), r.audio.channel(0) + 2205, r.audio.channel(0) + 2205 + 22050); rec.insert(rec.end(), static_cast<std::size_t>(22050 * 0.6), 0.0f);
      }
      wezt::AudioBuffer ab(1, rec.size()); std::copy(rec.begin(), rec.end(), ab.channel(0));
      wezt::io::writeWavFloat((fs::path(dir) / "takes.wav").string(), ab, 22050);
      t = call(s, "split_voice_takes", "{\"file\":\"takes.wav\"}", &err); CHECK(!err && t.find("2 takes") != std::string::npos); if (err || t.find("2 takes") == std::string::npos) std::printf("SPLIT: %s\n", t.c_str());
      call(s, "build_voice_bank_from_takes", "{\"file\":\"takes.wav\",\"use\":\"0=ah,1=ee\",\"name\":\"tk\",\"consent\":false}", &err); CHECK(err);            // no consent
      call(s, "build_voice_bank_from_takes", "{\"file\":\"takes.wav\",\"use\":\"\",\"name\":\"tk\",\"consent\":true}", &err); CHECK(err);                       // nothing named
      const std::string outside = (fs::temp_directory_path() / "wezt_outside_takes.wav").generic_string();
      fs::copy_file(fs::path(dir) / "takes.wav", outside, fs::copy_options::overwrite_existing);
      call(s, "build_voice_bank_from_takes", "{\"file\":\"" + outside + "\",\"use\":\"0=ah\",\"name\":\"tk\",\"consent\":true}", &err); CHECK(err);   // outside the work folder
      call(s, "split_voice_takes", "{\"file\":\"" + outside + "\"}", &err); CHECK(err);
      fs::remove(outside);
      call(s, "build_voice_bank_from_takes", "{\"file\":\"takes.wav\",\"use\":\"7=ah,0=zz\",\"name\":\"tk\",\"consent\":true}", &err); CHECK(err);               // nothing usable
      t = call(s, "build_voice_bank_from_takes", "{\"file\":\"takes.wav\",\"use\":\"0=ah,1=ee\",\"name\":\"tk\",\"owner\":\"tester\",\"consent\":true}", &err);
      CHECK(!err && t.find("2 vowel") != std::string::npos); if (err) std::printf("TAKES: %s\n", t.c_str());
      CHECK(fs::exists(fs::path(dir) / "audio" / "voices" / "tk.wvb"));
      t = call(s, "sing_lyrics", "{\"lyrics\":\"la lee\",\"voice_bank\":\"tk\"}", &err); CHECK(!err);
    }
    t = call(s, "list_voice_models", "{}", &err); CHECK(t.find("me") != std::string::npos);
    t = call(s, "sing_lyrics", "{\"lyrics\":\"la lee loo\",\"voice_bank\":\"me\"}", &err); CHECK(!err); if (err) std::printf("BANKSING: %s\n", t.c_str());
    CHECK(t.find("voice bank") != std::string::npos);
  }
  t = call(s, "save_session", "{\"name\":\"song\"}", &err); CHECK(!err && fs::exists(fs::path(dir) / "song.wezt"));
  t = call(s, "ask_tutor", "{\"question\":\"how do I sidechain?\"}", &err); CHECK(!err && !t.empty());
  t = call(s, "beat_detective", "{\"track\":\"Drums\",\"bpm\":90,\"grid\":0.25,\"strength\":0.8}", &err);   // synthetic drums are already on the grid; either outcome must be handled
  call(s, "beat_detective", "{\"track\":\"Nope\"}", &err); CHECK(err);
  {  // MIDI editing works on files inside the work folder only
    t = call(s, "edit_midi", "{\"file\":\"Test.mid\",\"operation\":\"describe\"}", &err);
    CHECK(!err && t.find("Bar 1") != std::string::npos);
    t = call(s, "edit_midi", "{\"file\":\"Test.mid\",\"operation\":\"quantize\",\"a\":0.5,\"output\":\"q.mid\"}", &err);
    CHECK(!err && fs::exists(fs::path(dir) / "q.mid"));
    call(s, "edit_midi", "{\"file\":\"/etc/passwd\",\"operation\":\"describe\"}", &err); CHECK(err);
    call(s, "edit_midi", "{\"file\":\"../x.mid\",\"operation\":\"describe\"}", &err); CHECK(err);
  }
  t = call(s, "sing_lyrics", "{\"lyrics\":\"la la la la\",\"voice\":\"soprano\"}", &err); CHECK(!err); if (err) std::printf("SING: %s\n", t.c_str());
  t = call(s, "get_state", "{}"); CHECK(t.find("Vocal (sung)") != std::string::npos);
  call(s, "sing_lyrics", "{\"lyrics\":\"la\",\"voice\":\"robot\"}", &err); CHECK(err);
  call(s, "sing_lyrics", "{\"lyrics\":\"\"}", &err); CHECK(err);
  t = call(s, "sing_lyrics", "{\"lyrics\":\"la la la la\",\"character\":\"gritty_rock\"}", &err); CHECK(!err); if (err) std::printf("CHARACTER: %s\n", t.c_str());
  call(s, "sing_lyrics", "{\"lyrics\":\"la\",\"character\":\"robot king\"}", &err); CHECK(err);
  call(s, "sing_lyrics", "{\"lyrics\":\"la la\",\"voice_model\":\"nobody\"}", &err); CHECK(err);
  call(s, "sing_lyrics", "{\"lyrics\":\"la la\",\"voice_bank\":\"nobody\"}", &err); CHECK(err);
  call(s, "build_voice_bank", "{\"recordings\":[{\"vowel\":\"ah\",\"track\":\"Melody\"}],\"name\":\"b\",\"consent\":false}", &err); CHECK(err);       // refuses without consent
  call(s, "build_voice_bank", "{\"recordings\":[{\"vowel\":\"zz\",\"track\":\"Melody\"}],\"name\":\"b\",\"consent\":true}", &err); CHECK(err);        // unknown vowel
  call(s, "build_voice_bank", "{\"recordings\":[{\"vowel\":\"ah\",\"track\":\"No such\"}],\"name\":\"b\",\"consent\":true}", &err); CHECK(err);       // unknown track
  call(s, "build_voice_bank", "{\"recordings\":[],\"name\":\"b\",\"consent\":true}", &err); CHECK(err);
  t = call(s, "sing_lyrics", "{\"lyrics\":\"la la la la\",\"voice_model\":\"x\"}", &err); if (!err) CHECK(t.find("voice model") != std::string::npos);   // the model trained above, if it exists
  call(s, "bogus", "{}", &err); CHECK(err);
  call(s, "new_session", "{}");
  t = call(s, "get_state", "{}"); CHECK(t.find("Tracks: 0") != std::string::npos);

  if (fails) { std::printf("%d failures\n", fails); return 1; }
  std::printf("mcp tests passed\n");
  return 0;
}
