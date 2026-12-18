#include "io/interchange.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

#include "util/json.h"

namespace wezt::io {
namespace {

using json::Value;

std::string percentEncode(const std::string& s) {
  std::string o;
  for (unsigned char c : s) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/' || c == ':') o += static_cast<char>(c);
    else { char b[4]; std::snprintf(b, sizeof b, "%%%02X", c); o += b; }
  }
  return o;
}
std::string percentDecode(const std::string& s) {
  std::string o;
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() + 0 && std::isxdigit(static_cast<unsigned char>(s[i + 1])) && std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
      o += static_cast<char>(std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
      i += 2;
    } else o += s[i];
  }
  return o;
}
std::string pathToUrl(const std::string& p) {
  if (p.empty()) return {};
  std::string q = p;
  std::replace(q.begin(), q.end(), '\\', '/');
  if (q.size() > 1 && q[1] == ':') q = "/" + q;   // C:/x -> /C:/x
  return "file://" + percentEncode(q);
}
std::string urlToPath(const std::string& u) {
  std::string s = u;
  if (s.rfind("file://localhost/", 0) == 0) s = s.substr(16);
  else if (s.rfind("file://", 0) == 0) s = s.substr(7);
  else return u;                                   // not a file URL: keep it as written
  s = percentDecode(s);
  if (s.size() > 2 && s[0] == '/' && std::isalpha(static_cast<unsigned char>(s[1])) && s[2] == ':') s = s.substr(1);   // /C:/x -> C:/x
  return s;
}

Value rational(double value, double rate) {
  Value v = Value::object();
  v.set("OTIO_SCHEMA", Value::string("RationalTime.1"));
  v.set("rate", Value::number(rate));
  v.set("value", Value::number(value));
  return v;
}
Value timeRange(double start, double duration, double rate) {
  Value v = Value::object();
  v.set("OTIO_SCHEMA", Value::string("TimeRange.1"));
  v.set("start_time", rational(start, rate));
  v.set("duration", rational(duration, rate));
  return v;
}
Value gap(double duration, double rate) {
  Value g = Value::object();
  g.set("OTIO_SCHEMA", Value::string("Gap.1"));
  g.set("name", Value::string(""));
  g.set("source_range", timeRange(0, duration, rate));
  g.set("metadata", Value::object());
  return g;
}

std::string schemaName(const Value& v) {
  const std::string s = v.getString("OTIO_SCHEMA");
  return s.substr(0, s.find('.'));
}

// A time in an OTIO file as a number of frames at `rate`.
bool timeOf(const Value* v, double rate, double& out) {
  if (!v || !v->isObject()) return false;
  const double r = v->getNumber("rate", 0);
  const Value* val = v->get("value");
  if (r <= 0 || !val || !val->isNumber() || !std::isfinite(val->num())) return false;
  out = val->num() * rate / r;
  return true;
}

}  // namespace

std::string toOtio(const EditTimeline& tl) {
  const double rate = tl.rate > 0 ? tl.rate : 48000.0;
  Value root = Value::object();
  root.set("OTIO_SCHEMA", Value::string("Timeline.1"));
  root.set("name", Value::string(tl.name));
  root.set("global_start_time", Value::null());
  root.set("metadata", Value::object());
  Value stack = Value::object();
  stack.set("OTIO_SCHEMA", Value::string("Stack.1"));
  stack.set("name", Value::string("tracks"));
  stack.set("source_range", Value::null());
  stack.set("metadata", Value::object());
  Value tracks = Value::array();
  for (const auto& tr : tl.tracks) {
    std::vector<EditClip> sorted;
    for (const auto& c : tr.clips) if (c.length > 0) sorted.push_back(c);
    std::stable_sort(sorted.begin(), sorted.end(), [](const EditClip& a, const EditClip& b) { return a.start < b.start; });
    std::vector<std::vector<EditClip>> lanes;       // overlapping clips need a lane of their own
    for (const auto& c : sorted) {
      bool placed = false;
      for (auto& lane : lanes) if (lane.back().start + lane.back().length <= c.start) { lane.push_back(c); placed = true; break; }
      if (!placed) lanes.push_back({c});
    }
    if (lanes.empty()) lanes.emplace_back();
    for (std::size_t li = 0; li < lanes.size(); ++li) {
      Value t = Value::object();
      t.set("OTIO_SCHEMA", Value::string("Track.1"));
      t.set("name", Value::string(li == 0 ? tr.name : tr.name + " " + std::to_string(li + 1)));
      t.set("kind", Value::string("Audio"));
      t.set("source_range", Value::null());
      t.set("metadata", Value::object());
      Value kids = Value::array();
      std::int64_t at = 0;
      for (const auto& c : lanes[li]) {
        if (c.start > at) kids.push(gap(static_cast<double>(c.start - at), rate));
        Value clip = Value::object();
        clip.set("OTIO_SCHEMA", Value::string("Clip.1"));
        clip.set("name", Value::string(c.name));
        clip.set("source_range", timeRange(static_cast<double>(c.offset), static_cast<double>(c.length), rate));
        Value ref = Value::object();
        if (c.file.empty()) { ref.set("OTIO_SCHEMA", Value::string("MissingReference.1")); }
        else {
          ref.set("OTIO_SCHEMA", Value::string("ExternalReference.1"));
          ref.set("target_url", Value::string(pathToUrl(c.file)));
        }
        ref.set("name", Value::string(c.name));
        ref.set("available_range", c.mediaLength > 0 ? timeRange(0, static_cast<double>(c.mediaLength), rate) : Value::null());
        ref.set("metadata", Value::object());
        clip.set("media_reference", ref);
        Value md = Value::object();
        if (c.gainDb != 0 || c.fadeIn > 0 || c.fadeOut > 0 || !c.selections.empty()) {
          Value w = Value::object();
          w.set("gain_db", Value::number(c.gainDb));
          w.set("fade_in", Value::number(static_cast<double>(c.fadeIn)));
          w.set("fade_out", Value::number(static_cast<double>(c.fadeOut)));
          w.set("rate", Value::number(rate));
          if (!c.selections.empty()) {
            Value sels = Value::array();
            for (const auto& sel : c.selections) {
              Value o = Value::object();
              o.set("name", Value::string(sel.name));
              o.set("color", Value::number(sel.color));
              o.set("hidden", Value::boolean(sel.hidden));
              Value spans = Value::array();
              for (const auto& sp : sel.spans) { Value pr = Value::array(); pr.push(Value::number(static_cast<double>(sp.first))); pr.push(Value::number(static_cast<double>(sp.second))); spans.push(pr); }
              o.set("spans", spans);
              sels.push(o);
            }
            w.set("selections", sels);
          }
          md.set("wezt", w);
        }
        clip.set("metadata", md);
        kids.push(clip);
        at = c.start + c.length;
      }
      t.set("children", kids);
      tracks.push(t);
    }
  }
  stack.set("children", tracks.isArray() ? tracks : Value::array());
  root.set("tracks", stack);
  return root.dump();
}

namespace {

struct OtioCtx {
  EditTimeline* tl;
  std::vector<std::string>* warnings;
  int skipped = 0;
  void warn(const std::string& m) { if (warnings) warnings->push_back(m); }
};

// Walks a track's children in order; `at` is the running position in frames at tl->rate.
void readChildren(OtioCtx& cx, const Value& kids, EditTrack& out, double& at, int depth) {
  if (!kids.isArray() || depth > 8) return;
  const double rate = cx.tl->rate;
  for (const auto& k : kids.items()) {
    const std::string schema = schemaName(k);
    if (schema == "Gap") {
      double d = 0;
      if (timeOf(k.get("source_range") ? k.get("source_range")->get("duration") : nullptr, rate, d) && d > 0) at += d;
    } else if (schema == "Clip") {
      const Value* sr = k.get("source_range");
      double dur = 0, start = 0;
      const Value* ref = k.get("media_reference");
      if (!ref && k.get("media_references")) {   // newer files keep several references and name the active one
        const Value* refs = k.get("media_references");
        const Value* key = k.get("active_media_reference_key");
        if (refs->isObject()) {
          if (key && key->isString() && refs->get(key->str())) ref = refs->get(key->str());
          else if (!refs->members().empty()) ref = &refs->members().begin()->second;
        }
      }
      double availStart = 0, availDur = 0;
      const bool haveAvail = ref && timeOf(ref->get("available_range") ? ref->get("available_range")->get("start_time") : nullptr, rate, availStart) &&
                             timeOf(ref->get("available_range") ? ref->get("available_range")->get("duration") : nullptr, rate, availDur);
      if (sr && timeOf(sr->get("duration"), rate, dur)) { if (!timeOf(sr->get("start_time"), rate, start)) start = haveAvail ? availStart : 0; }
      else if (haveAvail) { dur = availDur; start = availStart; }   // no source range: the whole media plays
      else { cx.warn("a clip without a length was skipped: " + k.getString("name")); ++cx.skipped; continue; }
      if (dur <= 0) { cx.warn("a clip with no length was skipped: " + k.getString("name")); continue; }
      EditClip c;
      c.name = k.getString("name");
      c.file = ref && schemaName(*ref) == "ExternalReference" ? urlToPath(ref->getString("target_url")) : std::string();
      c.start = static_cast<std::int64_t>(std::llround(at));
      c.offset = static_cast<std::int64_t>(std::llround(std::max(0.0, haveAvail ? start - availStart : start)));
      c.length = static_cast<std::int64_t>(std::llround(dur));
      if (haveAvail) c.mediaLength = static_cast<std::int64_t>(std::llround(availDur));
      if (const Value* md = k.get("metadata")) if (const Value* w = md->get("wezt")) if (w->isObject()) {
        const double r = w->getNumber("rate", 0) > 0 ? w->getNumber("rate") : rate;
        const double g = w->getNumber("gain_db", 0);
        c.gainDb = std::isfinite(g) ? std::clamp(g, -96.0, 24.0) : 0.0;
        auto fr = [&](const char* key) { const double v = w->getNumber(key, 0); return std::isfinite(v) && v > 0 ? static_cast<std::int64_t>(std::llround(v * rate / r)) : std::int64_t{0}; };
        c.fadeIn = std::min(fr("fade_in"), c.length); c.fadeOut = std::min(fr("fade_out"), c.length);
        if (const Value* sels = w->get("selections")) if (sels->isArray()) {   // saved Pitch Editor selections (frames of the media at the metadata's rate)
          for (const Value& o : sels->items()) {
            const Value* sp = o.get("spans");
            if (!o.isObject() || o.getString("name").empty() || !sp || !sp->isArray()) continue;
            EditSelection sel;
            sel.name = o.getString("name");
            const double col = o.getNumber("color", -1);
            sel.color = std::isfinite(col) && col >= 0 && col < 1000000 ? static_cast<int>(col) : -1;
            sel.hidden = o.getBool("hidden", false);
            for (const Value& pr : sp->items()) {
              if (!pr.isArray() || pr.items().size() < 2 || !pr.items()[0].isNumber() || !pr.items()[1].isNumber()) continue;
              const double a = pr.items()[0].num(), b = pr.items()[1].num();
              if (!std::isfinite(a) || !std::isfinite(b) || a < 0 || b <= a) continue;
              sel.spans.emplace_back(static_cast<std::int64_t>(std::llround(a * rate / r)), static_cast<std::int64_t>(std::llround(b * rate / r)));
            }
            if (!sel.spans.empty()) c.selections.push_back(std::move(sel));
          }
        }
      }
      out.clips.push_back(std::move(c));
      at += dur;
    } else if (schema == "Track") {   // a nested sequence plays in line
      if (const Value* inner = k.get("children")) readChildren(cx, *inner, out, at, depth + 1);
    } else if (schema == "Transition") {
      // a transition overlaps its neighbours; their own ranges already say what plays
    } else if (!schema.empty()) {
      cx.warn("skipped an item of type " + schema);
      ++cx.skipped;
    }
  }
}

}  // namespace

bool fromOtio(const std::string& text, EditTimeline& tl, std::vector<std::string>* warnings, std::string* error) {
  Value root;
  std::string e;
  if (!json::parse(text, root, &e)) { if (error) *error = "not a valid OpenTimelineIO file: " + e; return false; }
  if (!root.isObject() || schemaName(root) != "Timeline") { if (error) *error = "not an OpenTimelineIO timeline"; return false; }
  const Value* stack = root.get("tracks");
  if (!stack || !stack->isObject() || !stack->get("children") || !stack->get("children")->isArray()) { if (error) *error = "the timeline has no tracks"; return false; }
  if (!(tl.rate > 0)) tl.rate = 48000.0;
  tl.name = root.getString("name", "Imported timeline");
  tl.tracks.clear();
  OtioCtx cx{&tl, warnings};
  int videoSkipped = 0, n = 0;
  for (const auto& t : stack->get("children")->items()) {
    if (schemaName(t) != "Track") { cx.warn("skipped a " + (schemaName(t).empty() ? std::string("non-track item") : schemaName(t)) + " in the stack"); continue; }
    const std::string kind = t.getString("kind", "Audio");
    if (kind != "Audio") { ++videoSkipped; continue; }
    EditTrack tr;
    tr.name = t.getString("name");
    if (tr.name.empty()) tr.name = "Track " + std::to_string(++n); else ++n;
    double at = 0;
    if (const Value* kids = t.get("children")) readChildren(cx, *kids, tr, at, 0);
    tl.tracks.push_back(std::move(tr));
  }
  if (videoSkipped) cx.warn(std::to_string(videoSkipped) + " video track(s) were left out (this program has no video tracks)");
  return true;
}

// ---------------------------------------------------------------------------------------------
std::string timecodeFromFrames(std::int64_t frames, int fps) {
  if (frames < 0) frames = 0;
  if (fps <= 0) fps = 25;
  const std::int64_t f = frames % fps, secs = frames / fps;
  char b[40];
  std::snprintf(b, sizeof b, "%02lld:%02lld:%02lld:%02lld", static_cast<long long>((secs / 3600) % 100), static_cast<long long>((secs / 60) % 60), static_cast<long long>(secs % 60), static_cast<long long>(f));
  return b;
}

bool framesFromTimecode(const std::string& tc, int fps, std::int64_t& frames) {
  if (fps <= 0) return false;
  int h = 0, m = 0, s = 0, f = 0;
  char sep1, sep2, sep3;
  std::istringstream is(tc);
  if (!(is >> h >> sep1 >> m >> sep2 >> s >> sep3 >> f)) return false;
  if (sep1 != ':' || sep2 != ':' || sep3 != ':') return false;   // ';' marks drop frame
  std::string rest;
  if (is >> rest) return false;
  if (h < 0 || m < 0 || m > 59 || s < 0 || s > 59 || f < 0 || f >= fps) return false;
  frames = ((static_cast<std::int64_t>(h) * 60 + m) * 60 + s) * fps + f;
  return true;
}

namespace {
std::int64_t toFrames(std::int64_t samples, double rate, int fps) { return static_cast<std::int64_t>(std::llround(static_cast<double>(samples) * fps / rate)); }
std::int64_t toSamples(std::int64_t frames, double rate, int fps) { return static_cast<std::int64_t>(std::llround(static_cast<double>(frames) * rate / fps)); }
std::string oneLine(std::string s) { for (char& c : s) if (c == '\n' || c == '\r') c = ' '; return s; }
}  // namespace

std::string toEdl(const EditTrack& track, double rate, const EdlOptions& o) {
  const int fps = (o.fps == 24 || o.fps == 25 || o.fps == 30) ? o.fps : 25;
  const std::int64_t base = static_cast<std::int64_t>(std::llround(o.startSeconds * fps));
  std::vector<EditClip> v;
  for (const auto& c : track.clips) if (c.length > 0) v.push_back(c);
  std::stable_sort(v.begin(), v.end(), [](const EditClip& a, const EditClip& b) { return a.start < b.start; });
  std::string out = "TITLE: " + oneLine(o.title.empty() ? track.name : o.title) + "\nFCM: NON-DROP FRAME\n\n";
  int n = 0;
  for (const auto& c : v) {
    const std::int64_t srcIn = toFrames(c.offset, rate, fps), srcOut = std::max(srcIn + 1, toFrames(c.offset + c.length, rate, fps));
    const std::int64_t recIn = base + toFrames(c.start, rate, fps), recOut = std::max(recIn + 1, base + toFrames(c.start + c.length, rate, fps));
    char line[160];
    std::snprintf(line, sizeof line, "%03d  AX       AA    C        %s %s %s %s\n", ++n, timecodeFromFrames(srcIn, fps).c_str(), timecodeFromFrames(srcOut, fps).c_str(), timecodeFromFrames(recIn, fps).c_str(), timecodeFromFrames(recOut, fps).c_str());
    out += line;
    out += "* FROM CLIP NAME: " + oneLine(c.name) + "\n";
    if (!c.file.empty()) out += "* SOURCE FILE: " + oneLine(c.file) + "\n";
    for (const auto& sel : c.selections) {   // saved Pitch Editor selections as comments (name last, so it may hold anything but a line break)
      std::string sp;
      for (const auto& pr : sel.spans) sp += (sp.empty() ? "" : ",") + std::to_string(pr.first) + ":" + std::to_string(pr.second);
      if (sp.empty()) continue;
      out += "* WEZT SELECTION: color=" + std::to_string(sel.color) + " hidden=" + (sel.hidden ? "1" : "0") + " spans=" + sp + " name=" + oneLine(sel.name) + "\n";
    }
    out += "\n";
  }
  return out;
}

bool fromEdl(const std::string& text, double rate, const EdlOptions& o, EditTrack& out, std::vector<std::string>* warnings, std::string* error) {
  const int fps = (o.fps == 24 || o.fps == 25 || o.fps == 30) ? o.fps : 25;
  const std::int64_t base = static_cast<std::int64_t>(std::llround(o.startSeconds * fps));
  auto warn = [&](const std::string& m) { if (warnings) warnings->push_back(m); };
  out = EditTrack{};
  std::istringstream is(text);
  std::string line;
  int events = 0;
  bool sawTitle = false, sawEvent = false;
  EditClip* last = nullptr;
  auto trim = [](std::string s) { const auto a = s.find_first_not_of(" \t\r\n"); if (a == std::string::npos) return std::string(); const auto b = s.find_last_not_of(" \t\r\n"); return s.substr(a, b - a + 1); };
  while (std::getline(is, line)) {
    line = trim(line);
    if (line.empty()) continue;
    if (line.rfind("TITLE:", 0) == 0) { out.name = trim(line.substr(6)); sawTitle = true; continue; }
    if (line.rfind("FCM:", 0) == 0) {
      std::string v = trim(line.substr(4));
      std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
      if (v.rfind("DROP", 0) == 0) { if (error) *error = "drop-frame timecode (29.97) is not supported; use a 24, 25 or 30 fps non-drop list"; return false; }
      continue;
    }
    if (line[0] == '*') {
      if (!last) continue;
      auto starts = [&](const char* p) { return line.size() > std::strlen(p) && line.compare(1, std::strlen(p), p) == 0; };
      for (const char* key : {" FROM CLIP NAME:", " CLIP NAME:"}) if (starts(key)) { last->name = trim(line.substr(1 + std::strlen(key))); break; }
      if (starts(" SOURCE FILE:")) last->file = trim(line.substr(1 + std::strlen(" SOURCE FILE:")));
      if (starts(" WEZT SELECTION:")) {
        std::istringstream ss(trim(line.substr(1 + std::strlen(" WEZT SELECTION:"))));
        std::string tok, name, spans;
        int color = -1; bool hidden = false;
        const std::string rest = ss.str();
        const auto np = rest.find(" name=");
        if (np != std::string::npos) name = trim(rest.substr(np + 6));
        std::istringstream head(np == std::string::npos ? rest : rest.substr(0, np));
        while (head >> tok) {
          if (tok.rfind("color=", 0) == 0) color = static_cast<int>(std::strtol(tok.c_str() + 6, nullptr, 10));
          else if (tok.rfind("hidden=", 0) == 0) hidden = tok.size() > 7 && tok[7] == '1';
          else if (tok.rfind("spans=", 0) == 0) spans = tok.substr(6);
        }
        EditSelection sel; sel.name = name; sel.color = color >= 0 && color < 1000000 ? color : -1; sel.hidden = hidden;
        std::istringstream ps(spans); std::string one;
        while (std::getline(ps, one, ',')) {
          const auto c = one.find(':');
          if (c == std::string::npos) continue;
          const long long a = std::strtoll(one.c_str(), nullptr, 10), b = std::strtoll(one.c_str() + c + 1, nullptr, 10);
          if (a >= 0 && b > a) sel.spans.emplace_back(a, b);
        }
        if (!sel.name.empty() && !sel.spans.empty()) last->selections.push_back(std::move(sel));
      }
      continue;
    }
    if (!std::isdigit(static_cast<unsigned char>(line[0]))) continue;   // other header lines
    std::istringstream ls(line);
    std::string num, reel, trk, edit, a, b, c, d;
    if (!(ls >> num >> reel >> trk >> edit)) { warn("a line that is not an event was skipped: " + line); continue; }
    sawEvent = true;
    std::string wipe;
    if (edit != "C") { warn("event " + num + ": only cuts are read (found " + edit + ")"); last = nullptr; continue; }
    if (!(ls >> a >> b >> c >> d)) { warn("event " + num + " has no timecodes"); last = nullptr; continue; }
    if (trk == "V") { warn("event " + num + ": video-only event skipped"); last = nullptr; continue; }
    std::int64_t si, so, ri, ro;
    if (!framesFromTimecode(a, fps, si) || !framesFromTimecode(b, fps, so) || !framesFromTimecode(c, fps, ri) || !framesFromTimecode(d, fps, ro)) { warn("event " + num + ": unreadable timecode (drop frame or the wrong frame rate?)"); last = nullptr; continue; }
    if (ro <= ri || so <= si) { warn("event " + num + " has no length"); last = nullptr; continue; }
    if (ri < base) { warn("event " + num + " starts before the list start time and was skipped"); last = nullptr; continue; }
    EditClip clip;
    clip.name = reel;
    clip.offset = toSamples(si, rate, fps);
    clip.length = toSamples(ro - ri, rate, fps);
    clip.start = toSamples(ri - base, rate, fps);
    if (clip.length <= 0) { last = nullptr; continue; }
    out.clips.push_back(std::move(clip));
    last = &out.clips.back();
    ++events;
  }
  if (!sawEvent) { if (error) *error = sawTitle ? "the list has no events" : "not an EDL"; return false; }
  if (out.name.empty()) out.name = "EDL";
  if (events == 0) { if (error) *error = "no cut events could be read"; return false; }
  return true;
}

}  // namespace wezt::io
