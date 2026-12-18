#include "session/timeline_io.h"

#include <algorithm>
#include <filesystem>

namespace wezt::session {
namespace fs = std::filesystem;

io::EditTrack editTrackOf(Session& s, TrackId id) {
  io::EditTrack et;
  Track* t = s.track(id);
  if (!t) return et;
  et.name = t->name;
  for (const auto& c : t->source->playlist()) {
    io::EditClip e;
    e.name = c.name.empty() ? fs::path(c.file).stem().string() : c.name;
    e.file = c.file; e.start = c.start; e.offset = c.offset; e.length = c.length;
    e.gainDb = c.gainDb; e.fadeIn = c.fadeIn; e.fadeOut = c.fadeOut;
    for (const auto& nm : c.noteSetOrder) {   // saved Pitch Editor selections travel in the clip metadata
      const auto it = c.noteSets.find(nm);
      if (it == c.noteSets.end() || it->second.empty()) continue;
      io::EditSelection sel;
      sel.name = nm; sel.spans.assign(it->second.begin(), it->second.end());
      const auto col = c.noteSetColor.find(nm);
      sel.color = col == c.noteSetColor.end() ? -1 : col->second;
      sel.hidden = c.noteSetHidden.count(nm) > 0;
      e.selections.push_back(std::move(sel));
    }
    e.mediaLength = c.audio ? static_cast<std::int64_t>(c.audio->frames) : 0;
    et.clips.push_back(std::move(e));
  }
  return et;
}

std::string resolveMedia(const std::vector<std::string>& dirs, const std::string& file, const std::string& name) {
  std::error_code ec;
  if (!file.empty() && fs::is_regular_file(file, ec)) return file;
  std::string base = file.empty() ? name : fs::path(file).filename().string();
  if (base.empty()) return {};
  if (fs::path(base).extension().empty()) base += ".wav";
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

namespace {
// Puts the saved selections of an imported clip back, in order, with their colours and hidden flags.
void applySelections(Session& s, TrackId t, int clipId, const io::EditClip& ec) {
  for (const auto& sel : ec.selections) {
    if (!s.setClipNoteSet(t, clipId, sel.name, Session::NoteSpans(sel.spans.begin(), sel.spans.end()))) continue;
    if (sel.color >= 0) s.setClipNoteSetColor(t, clipId, sel.name, sel.color);
    if (sel.hidden) s.setClipNoteSetHidden(t, clipId, sel.name, true);
  }
}
}  // namespace

PlaceResult placeTimeline(Session& s, const io::EditTimeline& tl, const std::vector<std::string>& searchDirs) {
  PlaceResult r;
  std::vector<std::string> dirs{s.recordFolder()};
  dirs.insert(dirs.end(), searchDirs.begin(), searchDirs.end());
  for (const auto& et : tl.tracks) {
    const TrackId id = s.addTrack(et.name.empty() ? "Track" : et.name, false, {0, 1});
    if (id < 0) continue;
    r.made.push_back(id);
    for (const auto& ec : et.clips) {
      const std::string resolved = resolveMedia(dirs, ec.file, ec.name);
      int cid = -1;
      std::string err;
      if (!resolved.empty()) cid = s.addFileClip(id, resolved, ec.start, &err);
      Track* t = s.track(id);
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
        applySelections(s, id, cid, ec);
      } else {                                                  // file not found (or not a WAV): an offline clip keeps the place and the name
        Clip c;
        c.file = ec.file; c.name = ec.name; c.start = std::max<std::int64_t>(0, ec.start); c.offset = std::max<std::int64_t>(0, ec.offset); c.length = std::max<std::int64_t>(1, ec.length);
        c.muted = false; c.gainDb = static_cast<float>(ec.gainDb); c.fadeIn = std::min(ec.fadeIn, c.length / 2); c.fadeOut = std::min(ec.fadeOut, c.length / 2);
        const int ocid = s.addClip(id, std::move(c));
        if (ocid >= 0) applySelections(s, id, ocid, ec);
        ++r.offline;
      }
      ++r.clips;
    }
  }
  return r;
}

}  // namespace wezt::session
