#include "library/connectors.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "io/http_fetch.h"
#include "util/json.h"
#include "util/prefs.h"

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace wezt::library {
namespace fs = std::filesystem;

const std::vector<Partner>& partners() {
  static const std::vector<Partner> list = {
    {"splice", "Splice", "Splice has no public programming interface. Download sounds in the Splice app and Wezt reads the folder it saves them in.", Kind::Folder, {"~/Splice"}, false},
    {"soundly", "Soundly", "Soundly has no public programming interface. Point this at the folder of sounds you downloaded or exported from Soundly.", Kind::Folder, {}, false},
    {"prosound", "Pro Sound Effects", "Pro Sound Effects libraries are files you download. Point this at the folder that holds them.", Kind::Folder, {}, false},
    {"freesound", "Freesound", "Online search of freesound.org (Creative Commons sounds). Needs a free API key from freesound.org.", Kind::Online, {}, true},
    {"openverse", "Openverse", "Online search of openly licensed audio (openverse.org). No key needed.", Kind::Online, {}, false},
  };
  return list;
}

const Partner* findPartner(const std::string& id) {
  for (const auto& p : partners()) if (p.id == id) return &p;
  return nullptr;
}

std::string detectFolder(const Partner& p) {
  const char* home = std::getenv("HOME");
#if defined(_WIN32)
  if (!home) home = std::getenv("USERPROFILE");
#endif
  for (std::string d : p.defaultFolders) {
    if (!d.empty() && d[0] == '~') { if (!home) continue; d = std::string(home) + d.substr(1); }
    std::error_code ec;
    if (fs::is_directory(d, ec)) return d;
  }
  return {};
}

std::string settingsPath() {
  const std::string pp = prefsPath();
  if (pp.empty()) return {};
  return (fs::path(pp).parent_path() / "connectors.txt").string();
}

bool loadSettings(const std::string& path, Settings& out) {
  std::ifstream f(path);
  if (!f) return false;
  Settings s;
  std::string line;
  while (std::getline(f, line)) {
    const auto eq = line.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
    if (k == "freesoundKey") { for (char ch : v) { if (!std::isalnum(static_cast<unsigned char>(ch))) break; s.freesoundKey += ch; } }
    else if (k.rfind("folder.", 0) == 0 && k.size() > 7 && !v.empty()) s.folders[k.substr(7)] = v;
  }
  out = s;
  return true;
}

bool saveSettings(const std::string& path, const Settings& s) {
  std::error_code ec;
  if (!fs::path(path).parent_path().empty()) fs::create_directories(fs::path(path).parent_path(), ec);
  { std::ofstream f(path, std::ios::trunc); if (!f) return false; f.close(); }
#if !defined(_WIN32)
  chmod(path.c_str(), 0600);   // before the key goes in
#endif
  std::ofstream f(path, std::ios::trunc);
  if (!f) return false;
  for (const auto& kv : s.folders) {
    if (kv.first.find_first_of("=\r\n") != std::string::npos || kv.second.find_first_of("\r\n") != std::string::npos) continue;
    f << "folder." << kv.first << "=" << kv.second << "\n";
  }
  if (!s.freesoundKey.empty()) f << "freesoundKey=" << s.freesoundKey << "\n";
  return static_cast<bool>(f);
}

Fetcher defaultFetcher() {
  return [](const std::string& url, const std::vector<std::string>& headers, std::string& body, std::string* err) {
    io::HttpOptions o; o.headers = headers;
    return io::httpGet(url, body, err, o);
  };
}

std::string licenceShort(const std::string& licIn, const std::string& version) {
  std::string l = licIn;
  std::transform(l.begin(), l.end(), l.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  auto has = [&](const char* s) { return l.find(s) != std::string::npos; };
  if (has("creativecommons 0") || has("creative commons 0") || has("zero") || has("cc0") || has("/publicdomain/") || l == "pdm") return "CC0";
  std::string out;
  if (has("noncommercial") || has("by-nc") || has("/nc")) {
    out = has("by-nc-sa") ? "CC BY-NC-SA" : has("by-nc-nd") ? "CC BY-NC-ND" : "CC BY-NC";
  } else if (has("by-sa")) out = "CC BY-SA";
  else if (has("by-nd")) out = "CC BY-ND";
  else if (has("attribution") || l == "by" || has("/by/") || has("cc by")) out = "CC BY";
  else return licIn;
  // a version in an address like .../licenses/by/4.0/
  if (version.empty()) {
    const auto at = l.find("/licenses/");
    if (at != std::string::npos) {
      std::string rest = l.substr(at + 10);
      const auto slash = rest.find('/');
      if (slash != std::string::npos) {
        std::string v = rest.substr(slash + 1);
        v = v.substr(0, v.find('/'));
        if (!v.empty() && std::isdigit(static_cast<unsigned char>(v[0]))) out += " " + v;
      }
    }
  } else out += " " + version;
  return out;
}

namespace {
void finishHit(SoundHit& h) {
  const std::string s = h.licence;
  h.commercialOk = s.find("NC") == std::string::npos;
  h.needsCredit = s != "CC0";
}
}  // namespace

bool parseFreesound(const std::string& text, std::vector<SoundHit>& out, std::string* err) {
  json::Value v;
  std::string e;
  if (!json::parse(text, v, &e) || !v.isObject()) { if (err) *err = "the answer from Freesound was not understood"; return false; }
  const auto* detail = v.get("detail");
  if (detail && detail->isString()) { if (err) *err = "Freesound says: " + detail->str(); return false; }
  const auto* res = v.get("results");
  if (!res || !res->isArray()) { if (err) *err = "the answer from Freesound had no results list"; return false; }
  out.clear();
  for (const auto& r : res->items()) {
    if (!r.isObject()) continue;
    SoundHit h;
    h.source = "Freesound";
    const auto* id = r.get("id");
    h.id = id && id->isNumber() ? std::to_string(static_cast<long long>(id->num())) : r.getString("id");
    h.name = r.getString("name");
    h.creator = r.getString("username");
    h.licenceUrl = r.getString("license");
    h.licence = licenceShort(h.licenceUrl);
    h.seconds = r.getNumber("duration");
    h.pageUrl = r.getString("url");
    if (const auto* pv = r.get("previews")) { h.previewUrl = pv->getString("preview-hq-mp3"); if (h.previewUrl.empty()) h.previewUrl = pv->getString("preview-lq-mp3"); }
    if (h.id.empty() || h.previewUrl.empty() || !io::httpUrlAllowed(h.previewUrl)) continue;   // nothing to play
    if (!h.pageUrl.empty() && !io::httpUrlAllowed(h.pageUrl)) h.pageUrl.clear();
    finishHit(h);
    out.push_back(std::move(h));
  }
  return true;
}

bool parseOpenverse(const std::string& text, std::vector<SoundHit>& out, std::string* err) {
  json::Value v;
  if (!json::parse(text, v, nullptr) || !v.isObject()) { if (err) *err = "the answer from Openverse was not understood"; return false; }
  const auto* detail = v.get("detail");
  if (detail && detail->isString()) { if (err) *err = "Openverse says: " + detail->str(); return false; }
  const auto* res = v.get("results");
  if (!res || !res->isArray()) { if (err) *err = "the answer from Openverse had no results list"; return false; }
  out.clear();
  for (const auto& r : res->items()) {
    if (!r.isObject()) continue;
    SoundHit h;
    h.source = "Openverse";
    h.id = r.getString("id");
    h.name = r.getString("title");
    h.creator = r.getString("creator");
    h.licenceUrl = r.getString("license_url");
    h.licence = licenceShort(r.getString("license"), r.getString("license_version"));
    const double d = r.getNumber("duration");
    h.seconds = d > 0 ? d / 1000.0 : 0.0;     // Openverse reports milliseconds
    h.previewUrl = r.getString("url");
    h.pageUrl = r.getString("foreign_landing_url");
    if (h.id.empty() || h.previewUrl.empty() || !io::httpUrlAllowed(h.previewUrl)) continue;
    if (!h.pageUrl.empty() && !io::httpUrlAllowed(h.pageUrl)) h.pageUrl.clear();
    finishHit(h);
    out.push_back(std::move(h));
  }
  return true;
}

bool searchFreesound(const std::string& query, const std::string& key, const Fetcher& fetch, std::vector<SoundHit>& out, std::string* err) {
  if (key.empty()) { if (err) *err = "Enter your Freesound API key first (free at freesound.org)"; return false; }
  if (query.empty()) { if (err) *err = "Type something to search for"; return false; }
  const std::string url = "https://freesound.org/apiv2/search/text/?query=" + io::urlEncode(query) + "&page_size=20&fields=id,name,username,license,duration,previews,url";
  std::string body;
  if (!fetch(url, {"Authorization: Token " + key}, body, err)) return false;
  return parseFreesound(body, out, err);
}

bool searchOpenverse(const std::string& query, const Fetcher& fetch, std::vector<SoundHit>& out, std::string* err) {
  if (query.empty()) { if (err) *err = "Type something to search for"; return false; }
  const std::string url = "https://api.openverse.org/v1/audio/?q=" + io::urlEncode(query) + "&page_size=20";
  std::string body;
  if (!fetch(url, {}, body, err)) return false;
  return parseOpenverse(body, out, err);
}

std::string creditLine(const SoundHit& h) {
  std::string s = "\"" + h.name + "\"";
  if (!h.creator.empty()) s += " by " + h.creator;
  if (!h.licence.empty()) s += ", " + h.licence;
  s += ", via " + h.source;
  if (!h.pageUrl.empty()) s += ": " + h.pageUrl;
  return s;
}

}  // namespace wezt::library
