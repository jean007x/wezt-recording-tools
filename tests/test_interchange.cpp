#include <cstdio>
#include <string>
#include <vector>

#include "io/interchange.h"

using namespace wezt::io;
static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static EditClip clip(const char* name, const char* file, long long start, long long off, long long len, long long media = 0) {
  EditClip c; c.name = name; c.file = file; c.start = start; c.offset = off; c.length = len; c.mediaLength = media; return c;
}

int main() {
  // Timecode maths
  CHECK(timecodeFromFrames(0, 25) == "00:00:00:00");
  CHECK(timecodeFromFrames(90000 + 2 * 25 + 12, 25) == "01:00:02:12");
  std::int64_t f = 0;
  CHECK(framesFromTimecode("01:00:02:12", 25, f) && f == 90062);
  CHECK(!framesFromTimecode("01:00:02;12", 25, f));      // drop frame
  CHECK(!framesFromTimecode("01:00:02:25", 25, f));      // frame out of range
  CHECK(!framesFromTimecode("garbage", 25, f));
  CHECK(!framesFromTimecode("01:61:00:00", 25, f));
  CHECK(!framesFromTimecode("01:00:00:00 x", 25, f));

  // OTIO round trip, sample accurate, with an overlap and a path needing encoding
  EditTimeline tl; tl.name = "Song"; tl.rate = 48000;
  EditTrack a; a.name = "Drums";
  a.clips = {clip("kick", "/media/my drums/kick #1.wav", 48000, 100, 96000, 480000), clip("snare", "/media/snare.wav", 240000, 0, 48000),
             clip("over", "/media/over.wav", 250000, 7, 1000)};     // overlaps snare
  EditTrack b; b.name = "Empty";
  tl.tracks = {a, b};
  const std::string otio = toOtio(tl);
  CHECK(otio.find("Timeline.1") != std::string::npos);
  CHECK(otio.find("kick%20%231.wav") != std::string::npos);
  EditTimeline back; back.rate = 48000;
  std::vector<std::string> warn; std::string err;
  CHECK(fromOtio(otio, back, &warn, &err));
  CHECK(back.name == "Song");
  CHECK(back.tracks.size() == 3);                      // Drums, Drums 2 (overlap), Empty
  CHECK(back.tracks[0].clips.size() == 2);
  CHECK(back.tracks[0].clips[0].start == 48000 && back.tracks[0].clips[0].offset == 100 && back.tracks[0].clips[0].length == 96000);
  CHECK(back.tracks[0].clips[0].file == "/media/my drums/kick #1.wav");
  CHECK(back.tracks[0].clips[0].mediaLength == 480000);
  CHECK(back.tracks[0].clips[1].start == 240000);
  CHECK(back.tracks[1].name == "Drums 2" && back.tracks[1].clips.size() == 1 && back.tracks[1].clips[0].start == 250000 && back.tracks[1].clips[0].offset == 7);
  CHECK(back.tracks[2].clips.empty());

  // gain and fades travel in the metadata, at the file's own rate; bad values are tamed
  {
    EditTimeline g; g.rate = 48000; EditTrack gt; gt.name = "G";
    EditClip gc = clip("gc", "/m/g.wav", 0, 0, 48000); gc.gainDb = -3.5; gc.fadeIn = 480; gc.fadeOut = 9600; gt.clips = {gc, clip("plain", "/m/p.wav", 48000, 0, 100)}; g.tracks = {gt};
    const std::string text = toOtio(g);
    EditTimeline gb; gb.rate = 48000; CHECK(fromOtio(text, gb, nullptr, nullptr));
    CHECK(gb.tracks[0].clips.size() == 2 && gb.tracks[0].clips[0].gainDb == -3.5 && gb.tracks[0].clips[0].fadeIn == 480 && gb.tracks[0].clips[0].fadeOut == 9600);
    CHECK(gb.tracks[0].clips[1].gainDb == 0 && gb.tracks[0].clips[1].fadeIn == 0);
    EditTimeline g2; g2.rate = 24000; CHECK(fromOtio(text, g2, nullptr, nullptr));   // read at another session rate: fades convert
    CHECK(g2.tracks[0].clips[0].fadeIn == 240 && g2.tracks[0].clips[0].fadeOut == 4800);
    {   // saved Pitch Editor selections travel in the clip metadata, in order, with colour and hidden flag; other tools ignore them
      EditTimeline st; st.rate = 48000; EditTrack stt; stt.name = "Vox";
      EditClip sc = clip("sc", "/m/s.wav", 0, 0, 96000);
      EditSelection a1; a1.name = "chorus \"big\""; a1.color = 3; a1.spans = {{4800, 9600}, {48000, 52800}};
      EditSelection a2; a2.name = "verse"; a2.color = 0; a2.hidden = true; a2.spans = {{100, 200}};
      sc.selections = {a1, a2}; stt.clips = {sc, clip("none", "/m/n.wav", 96000, 0, 100)}; st.tracks = {stt};
      const std::string sj = toOtio(st);
      EditTimeline sb; sb.rate = 48000; CHECK(fromOtio(sj, sb, nullptr, nullptr));
      const auto& rc = sb.tracks[0].clips[0];
      CHECK(rc.selections.size() == 2 && rc.selections[0].name == "chorus \"big\"" && rc.selections[0].color == 3 && !rc.selections[0].hidden);
      CHECK(rc.selections[0].spans.size() == 2 && rc.selections[0].spans[1].first == 48000 && rc.selections[0].spans[1].second == 52800);
      CHECK(rc.selections[1].name == "verse" && rc.selections[1].hidden && rc.selections[1].color == 0);
      CHECK(sb.tracks[0].clips[1].selections.empty());
      EditTimeline s2; s2.rate = 24000; CHECK(fromOtio(sj, s2, nullptr, nullptr));   // another session rate: spans convert
      CHECK(s2.tracks[0].clips[0].selections[0].spans[0].first == 2400 && s2.tracks[0].clips[0].selections[0].spans[0].second == 4800);
      std::string bad = sj; const auto pos = bad.find("\"spans\""); CHECK(pos != std::string::npos);   // broken spans are dropped, not fatal
      bad.replace(pos, 7, "\"spanx\""); EditTimeline sbad; sbad.rate = 48000; CHECK(fromOtio(bad, sbad, nullptr, nullptr));
      CHECK(sbad.tracks[0].clips[0].selections.size() <= 1);
    }
    std::string wild = text; const auto at = wild.find("\"gain_db\":-3.5"); CHECK(at != std::string::npos);
    wild.replace(at, 14, "\"gain_db\":900"); EditTimeline gw; gw.rate = 48000; CHECK(fromOtio(wild, gw, nullptr, nullptr) && gw.tracks[0].clips[0].gainDb == 24.0);
  }

  // Windows path round trip
  EditTimeline w; EditTrack wt; wt.name = "T"; wt.clips = {clip("c", "C:\\Audio\\a b.wav", 0, 0, 10)}; w.tracks = {wt};
  EditTimeline wb; CHECK(fromOtio(toOtio(w), wb, nullptr, nullptr));
  CHECK(wb.tracks[0].clips[0].file == "C:/Audio/a b.wav");

  // Foreign file at another rate, video track, transition, no-kind track, media_references
  const char* foreign = R"({"OTIO_SCHEMA":"Timeline.1","name":"X","tracks":{"OTIO_SCHEMA":"Stack.1","children":[
    {"OTIO_SCHEMA":"Track.1","name":"V","kind":"Video","children":[]},
    {"OTIO_SCHEMA":"Track.1","name":"A","children":[
      {"OTIO_SCHEMA":"Gap.1","source_range":{"OTIO_SCHEMA":"TimeRange.1","start_time":{"OTIO_SCHEMA":"RationalTime.1","rate":24,"value":0},"duration":{"OTIO_SCHEMA":"RationalTime.1","rate":24,"value":24}}},
      {"OTIO_SCHEMA":"Clip.1","name":"c1","source_range":{"OTIO_SCHEMA":"TimeRange.1","start_time":{"OTIO_SCHEMA":"RationalTime.1","rate":24,"value":48},"duration":{"OTIO_SCHEMA":"RationalTime.1","rate":24,"value":12}},
       "media_reference":{"OTIO_SCHEMA":"ExternalReference.1","target_url":"file://localhost/tmp/a.wav","available_range":{"OTIO_SCHEMA":"TimeRange.1","start_time":{"OTIO_SCHEMA":"RationalTime.1","rate":24,"value":0},"duration":{"OTIO_SCHEMA":"RationalTime.1","rate":24,"value":240}}}},
      {"OTIO_SCHEMA":"Transition.1","name":"t"},
      {"OTIO_SCHEMA":"Clip.2","name":"c2","source_range":{"OTIO_SCHEMA":"TimeRange.1","start_time":{"OTIO_SCHEMA":"RationalTime.1","rate":48000,"value":0},"duration":{"OTIO_SCHEMA":"RationalTime.1","rate":48000,"value":480}},
       "active_media_reference_key":"DEFAULT_MEDIA","media_references":{"DEFAULT_MEDIA":{"OTIO_SCHEMA":"MissingReference.1"}}},
      {"OTIO_SCHEMA":"Weird.1"}
    ]}]}})";
  EditTimeline fo; fo.rate = 48000; warn.clear();
  CHECK(fromOtio(foreign, fo, &warn, &err));
  CHECK(fo.tracks.size() == 1);
  CHECK(fo.tracks[0].clips.size() == 2);
  CHECK(fo.tracks[0].clips[0].start == 48000 && fo.tracks[0].clips[0].offset == 96000 && fo.tracks[0].clips[0].length == 24000);
  CHECK(fo.tracks[0].clips[0].file == "/tmp/a.wav" && fo.tracks[0].clips[0].mediaLength == 480000);
  CHECK(fo.tracks[0].clips[0].gainDb == 0 && fo.tracks[0].clips[0].fadeIn == 0);   // another tool's file has no such metadata
  CHECK(fo.tracks[0].clips[1].start == 72000 && fo.tracks[0].clips[1].file.empty() && fo.tracks[0].clips[1].length == 480);
  CHECK(warn.size() >= 2);   // the video track and the unknown item

  // Malformed input
  EditTimeline bad;
  CHECK(!fromOtio("", bad, nullptr, &err) && !err.empty());
  CHECK(!fromOtio("{\"OTIO_SCHEMA\":\"Clip.1\"}", bad, nullptr, &err));
  CHECK(!fromOtio("{\"OTIO_SCHEMA\":\"Timeline.1\"}", bad, nullptr, &err));
  CHECK(!fromOtio("[1,2", bad, nullptr, &err));
  EditTimeline junk; CHECK(fromOtio(R"({"OTIO_SCHEMA":"Timeline.1","tracks":{"OTIO_SCHEMA":"Stack.1","children":[{"OTIO_SCHEMA":"Track.1","children":[{"OTIO_SCHEMA":"Clip.1","source_range":{"duration":{"rate":0,"value":5}}},{"OTIO_SCHEMA":"Gap.1"}]}]}})", junk, &warn, &err));
  CHECK(junk.tracks.size() == 1 && junk.tracks[0].clips.empty());

  // EDL
  EdlOptions o; o.fps = 25;
  EditTrack e; e.name = "Dialog";
  e.clips = {clip("line 1", "/m/l1.wav", 0, 48000, 96000), clip("line 2", "/m/l2.wav", 192000, 0, 48000)};
  const std::string edl = toEdl(e, 48000, o);
  CHECK(edl.find("TITLE: Dialog") == 0);
  CHECK(edl.find("FCM: NON-DROP FRAME") != std::string::npos);
  CHECK(edl.find("001  AX       AA    C        00:00:01:00 00:00:03:00 01:00:00:00 01:00:02:00") != std::string::npos);
  CHECK(edl.find("002  AX       AA    C        00:00:00:00 00:00:01:00 01:00:04:00 01:00:05:00") != std::string::npos);
  CHECK(edl.find("* FROM CLIP NAME: line 2") != std::string::npos && edl.find("* SOURCE FILE: /m/l2.wav") != std::string::npos);
  EditTrack r; warn.clear();
  CHECK(fromEdl(edl, 48000, o, r, &warn, &err));
  CHECK(r.name == "Dialog" && r.clips.size() == 2);
  CHECK(r.clips[0].start == 0 && r.clips[0].offset == 48000 && r.clips[0].length == 96000 && r.clips[0].name == "line 1" && r.clips[0].file == "/m/l1.wav");
  CHECK(r.clips[1].start == 192000 && r.clips[1].length == 48000);
  // Rounding to frames at 24 fps: 900 samples is under half a frame
  EditTrack small; small.clips = {clip("s", "", 900, 0, 48000)};
  EdlOptions o24; o24.fps = 24;
  EditTrack rs; CHECK(fromEdl(toEdl(small, 48000, o24), 48000, o24, rs, nullptr, nullptr));
  CHECK(rs.clips.size() == 1 && rs.clips[0].start == 0 && rs.clips[0].length == 48000);
  {   // saved selections ride along as comment lines; other readers skip them
    EditTrack et; et.name = "Vox"; EditClip c = clip("sc", "/m/s.wav", 0, 0, 96000);
    EditSelection a1; a1.name = "chorus  big | 1"; a1.color = 5; a1.hidden = true; a1.spans = {{4800, 9600}, {48000, 52800}};
    c.selections = {a1}; et.clips = {c};
    const std::string e = toEdl(et, 48000, EdlOptions{});
    CHECK(e.find("* WEZT SELECTION: color=5 hidden=1 spans=4800:9600,48000:52800 name=chorus  big | 1") != std::string::npos);
    EditTrack back; CHECK(fromEdl(e, 48000, EdlOptions{}, back, nullptr, nullptr));
    CHECK(back.clips.size() == 1 && back.clips[0].selections.size() == 1 && back.clips[0].selections[0].name == "chorus  big | 1" && back.clips[0].selections[0].color == 5 && back.clips[0].selections[0].hidden);
    CHECK(back.clips[0].selections[0].spans.size() == 2 && back.clips[0].selections[0].spans[1].second == 52800);
  }
  // Foreign EDL: dissolve, video event, drop frame refused, missing events
  const char* mixed = "TITLE: T\nFCM: NON-DROP FRAME\n\n001  A1 AA C        00:00:00:00 00:00:01:00 01:00:00:00 01:00:01:00\n002  A2 AA D    025 00:00:00:00 00:00:01:00 01:00:01:00 01:00:02:00\n003  A3 V  C        00:00:00:00 00:00:01:00 01:00:02:00 01:00:03:00\n004  A4 AA C        00:00:00:00 00:00:01:00 00:59:00:00 00:59:01:00\n005  A5 AA C        00:00:00:00 00:00:01;00 01:00:03:00 01:00:04:00\n006  A6 AA C        00:00:02:00 00:00:03:00 01:00:05:00 01:00:06:00\n* FROM CLIP NAME: sixth\n";
  warn.clear();
  CHECK(fromEdl(mixed, 48000, o, r, &warn, &err));
  CHECK(r.clips.size() == 2 && r.clips[0].name == "A1" && r.clips[1].name == "sixth" && r.clips[1].start == 5 * 48000 && r.clips[1].offset == 96000);
  CHECK(warn.size() == 4);
  CHECK(!fromEdl("TITLE: x\nFCM: DROP FRAME\n001 A AA C 00:00:00:00 00:00:01:00 01:00:00:00 01:00:01:00\n", 48000, o, r, nullptr, &err) && err.find("drop") != std::string::npos);
  CHECK(!fromEdl("hello world", 48000, o, r, nullptr, &err));
  CHECK(!fromEdl("TITLE: x\n", 48000, o, r, nullptr, &err));
  CHECK(!fromEdl("001 A AA D 025 00:00:00:00 00:00:01:00 01:00:00:00 01:00:01:00\n", 48000, o, r, nullptr, &err));

  if (g_fail == 0) std::puts("interchange tests passed");
  return g_fail ? 1 : 0;
}
