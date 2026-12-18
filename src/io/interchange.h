#pragma once
// Edit interchange with other tools, through two open, documented formats:
//  * OpenTimelineIO (.otio, JSON): tracks of clips and gaps, each clip pointing at its media file. Lossless at sample accuracy (times are
//    written as rational times at the session's sample rate). Reads the files other tools write, at any rate.
//  * CMX3600 EDL (.edl): the classic event list every editing and finishing system reads. Frame-accurate only (24, 25 or 30 fps, non-drop),
//    so positions are rounded to the nearest frame, and it carries one track per list.
// What travels: where each clip sits, which part of which file it plays, and its name. OTIO also carries clip gain and fades in the clip's
// metadata, which only this program uses; EDL has no place for them. What does not travel: plug-ins, automation, mixer settings. Nothing here is AAF or OMF, which are closed Avid/Microsoft containers.
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace wezt::io {

// A saved Pitch Editor selection: a named set of note time spans in frames of the clip's media file (at the timeline's rate), with its colour number and whether its bar is hidden.
struct EditSelection {
  std::string name;
  int color = -1;
  bool hidden = false;
  std::vector<std::pair<std::int64_t, std::int64_t>> spans;
};

struct EditClip {
  std::string name, file;            // file: path of the media (may be empty)
  std::int64_t start = 0;            // timeline position, in frames at the timeline's rate
  std::int64_t offset = 0;           // first frame played from the media
  std::int64_t length = 0;
  std::int64_t mediaLength = 0;      // frames in the whole media file when known, else 0
  double gainDb = 0;                 // clip gain and fades: OTIO only, kept in the clip's metadata ("wezt"); other tools ignore it, this program reads it back
  std::int64_t fadeIn = 0, fadeOut = 0;   // frames at the timeline's rate
  std::vector<EditSelection> selections;  // saved Pitch Editor selections, in their order: OTIO only (clip metadata "wezt"); this program reads them back
};
struct EditTrack { std::string name; std::vector<EditClip> clips; };
struct EditTimeline {
  std::string name = "Wezt session";
  double rate = 48000.0;
  std::vector<EditTrack> tracks;
};

// ---- OpenTimelineIO ----
// Clips that overlap on a track (OTIO tracks are strictly sequential) go to extra tracks named "<track> 2", "<track> 3", ...
std::string toOtio(const EditTimeline& t);
// Reads the audio tracks (a track with no kind counts as audio) of a Timeline; gaps place the clips, transitions and other items are skipped.
// `warnings` gets one line per thing that was left out. Times at any rate are converted to `t.rate` (set it before the call; default 48000).
bool fromOtio(const std::string& text, EditTimeline& t, std::vector<std::string>* warnings, std::string* error);

// ---- CMX3600 EDL ----
struct EdlOptions {
  int fps = 25;                      // 24, 25 or 30 (non-drop)
  double startSeconds = 3600.0;      // the timecode of timeline frame 0 (01:00:00:00)
  std::string title;
};
std::string timecodeFromFrames(std::int64_t frames, int fps);                       // "01:00:02:12"
bool framesFromTimecode(const std::string& tc, int fps, std::int64_t& frames);      // accepts ':' separators; refuses ';' (drop frame)
// One list for one track. `rate` is the sample rate the clip times are in.
std::string toEdl(const EditTrack& track, double rate, const EdlOptions& o);
// Reads cuts ("C" events); other edit types, speed changes and video-only events are skipped with a warning. Clip times come back in frames at `rate`.
bool fromEdl(const std::string& text, double rate, const EdlOptions& o, EditTrack& out, std::vector<std::string>* warnings, std::string* error);

}  // namespace wezt::io
