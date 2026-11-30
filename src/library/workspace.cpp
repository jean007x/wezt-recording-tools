#include "library/workspace.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace wezt::library {
namespace fs = std::filesystem;
namespace {

std::string lower(std::string s) { std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); }); return s; }
std::uint32_t le32(const unsigned char* p) { return static_cast<std::uint32_t>(p[0]) | static_cast<std::uint32_t>(p[1]) << 8 | static_cast<std::uint32_t>(p[2]) << 16 | static_cast<std::uint32_t>(p[3]) << 24; }
std::uint16_t le16(const unsigned char* p) { return static_cast<std::uint16_t>(p[0] | p[1] << 8); }
std::uint32_t be32(const unsigned char* p) { return static_cast<std::uint32_t>(p[0]) << 24 | static_cast<std::uint32_t>(p[1]) << 16 | static_cast<std::uint32_t>(p[2]) << 8 | static_cast<std::uint32_t>(p[3]); }
std::uint16_t be16(const unsigned char* p) { return static_cast<std::uint16_t>(p[0] << 8 | p[1]); }

bool readWav(std::ifstream& f, std::uintmax_t size, WsEntry& e) {
  unsigned char h[12];
  if (!f.read(reinterpret_cast<char*>(h), 12) || std::memcmp(h, "RIFF", 4) != 0 || std::memcmp(h + 8, "WAVE", 4) != 0) return false;
  bool haveFmt = false;
  std::uint32_t dataBytes = 0;
  bool haveData = false;
  int blockAlign = 0;
  for (int chunks = 0; chunks < 64; ++chunks) {
    unsigned char ch[8];
    if (!f.read(reinterpret_cast<char*>(ch), 8)) break;
    const std::uint32_t len = le32(ch + 4);
    if (std::memcmp(ch, "fmt ", 4) == 0 && len >= 16 && len <= 4096) {
      std::vector<unsigned char> b(len);
      if (!f.read(reinterpret_cast<char*>(b.data()), len)) return false;
      std::uint16_t tag = le16(b.data());
      e.channels = le16(b.data() + 2);
      e.rate = le32(b.data() + 4);
      blockAlign = le16(b.data() + 12);
      e.bits = le16(b.data() + 14);
      if (tag == 0xFFFE && len >= 26) tag = le16(b.data() + 24);   // extensible: the sub-format starts with the real tag
      if (tag != 1 && tag != 3) return false;                       // PCM or float only
      e.floating = tag == 3;
      haveFmt = true;
      if (len & 1) f.ignore(1);
    } else if (std::memcmp(ch, "data", 4) == 0) {
      dataBytes = len;
      haveData = true;
      const std::uintmax_t at = static_cast<std::uintmax_t>(f.tellg());
      if (at + dataBytes > size || dataBytes == 0xFFFFFFFFu) dataBytes = static_cast<std::uint32_t>(size > at ? size - at : 0);   // streamed or cut short
      break;
    } else {
      f.seekg(static_cast<std::streamoff>(len) + (len & 1), std::ios::cur);
    }
  }
  if (!haveFmt || !haveData || e.channels <= 0 || e.rate <= 0 || blockAlign <= 0) return false;
  e.seconds = static_cast<double>(dataBytes / static_cast<std::uint32_t>(blockAlign)) / e.rate;
  return true;
}

double extended80(const unsigned char* p) {   // an 80-bit IEEE extended number, big endian (the AIFF sample rate)
  const int exp = ((p[0] & 0x7F) << 8) | p[1];
  std::uint64_t mant = 0;
  for (int i = 0; i < 8; ++i) mant = (mant << 8) | p[2 + i];
  if (exp == 0 && mant == 0) return 0.0;
  return std::ldexp(static_cast<double>(mant), exp - 16383 - 63);
}

bool readAiff(std::ifstream& f, WsEntry& e) {
  unsigned char h[12];
  if (!f.read(reinterpret_cast<char*>(h), 12) || std::memcmp(h, "FORM", 4) != 0 || (std::memcmp(h + 8, "AIFF", 4) != 0 && std::memcmp(h + 8, "AIFC", 4) != 0)) return false;
  for (int chunks = 0; chunks < 64; ++chunks) {
    unsigned char ch[8];
    if (!f.read(reinterpret_cast<char*>(ch), 8)) return false;
    const std::uint32_t len = be32(ch + 4);
    if (std::memcmp(ch, "COMM", 4) == 0 && len >= 18 && len <= 4096) {
      std::vector<unsigned char> b(len);
      if (!f.read(reinterpret_cast<char*>(b.data()), len)) return false;
      e.channels = be16(b.data());
      const std::uint32_t frames = be32(b.data() + 2);
      e.bits = be16(b.data() + 6);
      e.rate = extended80(b.data() + 8);
      if (e.channels <= 0 || e.rate <= 0) return false;
      e.seconds = static_cast<double>(frames) / e.rate;
      return true;
    }
    f.seekg(static_cast<std::streamoff>(len) + (len & 1), std::ios::cur);
  }
  return false;
}

}  // namespace

bool readAudioInfo(const std::string& path, WsEntry& out) {
  std::error_code ec;
  const auto size = fs::file_size(path, ec);
  if (ec) return false;
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  WsEntry e = out;
  const std::string ext = lower(fs::path(path).extension().string());
  bool ok = false;
  if (ext == ".wav") ok = readWav(f, size, e);
  else if (ext == ".aif" || ext == ".aiff") ok = readAiff(f, e);
  if (ok) { e.known = true; out = e; }
  return ok;
}

std::vector<WsEntry> scanWorkspace(const std::vector<std::string>& dirs, std::size_t maxFiles, int maxDepth) {
  std::vector<WsEntry> out;
  std::set<std::string> seenDirs, seenFiles;
  for (const auto& d : dirs) {
    std::error_code ec;
    const std::string canon = fs::weakly_canonical(d, ec).string();
    if (ec || !fs::is_directory(canon, ec) || !seenDirs.insert(canon).second) continue;
    for (fs::recursive_directory_iterator it(canon, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
      if (it.depth() >= maxDepth) it.disable_recursion_pending();
      std::error_code e2;
      if (!it->is_regular_file(e2)) continue;
      const std::string ext = lower(it->path().extension().string());
      if (ext != ".wav" && ext != ".aif" && ext != ".aiff" && ext != ".mp3") continue;
      const std::string p = it->path().string();
      if (!seenFiles.insert(p).second) continue;
      if (out.size() >= maxFiles) return out;
      WsEntry e;
      e.path = p; e.name = it->path().stem().string(); e.ext = ext;
      e.bytes = it->file_size(e2);
      readAudioInfo(p, e);
      out.push_back(std::move(e));
    }
  }
  sortWorkspace(out, WsSort::Name, true);
  return out;
}

void sortWorkspace(std::vector<WsEntry>& v, WsSort by, bool asc) {
  auto key = [&](const WsEntry& e) -> double {
    switch (by) {
      case WsSort::Length: return e.seconds;
      case WsSort::Size: return static_cast<double>(e.bytes);
      case WsSort::Rate: return e.rate;
      case WsSort::Channels: return e.channels;
      default: return 0.0;
    }
  };
  std::stable_sort(v.begin(), v.end(), [&](const WsEntry& a, const WsEntry& b) {
    if (by == WsSort::Name) { const std::string x = lower(a.name), y = lower(b.name); return asc ? x < y : x > y; }
    const double x = key(a), y = key(b);
    if (x == y) return lower(a.name) < lower(b.name);   // ties keep a stable, readable order
    return asc ? x < y : x > y;
  });
}

std::vector<WsEntry> filterWorkspace(const std::vector<WsEntry>& v, const std::string& query) {
  struct Cond { char kind; char op; double val; };   // kind: l length, r rate, c channels
  std::vector<std::string> words;
  std::vector<Cond> conds;
  std::istringstream is(lower(query));
  std::string tok;
  while (is >> tok) {
    if (tok == "mono") { conds.push_back({'c', '=', 1}); continue; }
    if (tok == "stereo") { conds.push_back({'c', '=', 2}); continue; }
    const auto at = tok.find_first_of("<>=");
    if (at != std::string::npos && at > 0 && at + 1 < tok.size()) {
      const std::string name = tok.substr(0, at);
      char* end = nullptr;
      const double val = std::strtod(tok.c_str() + at + 1, &end);
      const char kind = name == "len" ? 'l' : name == "rate" ? 'r' : name == "ch" ? 'c' : 0;
      if (kind && end != tok.c_str() + at + 1 && *end == 0 && std::isfinite(val)) { conds.push_back({kind, tok[at], val}); continue; }
    }
    words.push_back(tok);
  }
  std::vector<WsEntry> out;
  for (const auto& e : v) {
    bool ok = true;
    const std::string hay = lower(e.name + " " + e.path);
    for (const auto& w : words) if (hay.find(w) == std::string::npos) { ok = false; break; }
    for (const auto& c : conds) {
      if (!ok) break;
      if (!e.known) { ok = false; break; }   // a header filter cannot match a file whose header is unknown
      const double x = c.kind == 'l' ? e.seconds : c.kind == 'r' ? e.rate : e.channels;
      ok = c.op == '<' ? x < c.val : c.op == '>' ? x > c.val : std::fabs(x - c.val) < 1e-6;
    }
    if (ok) out.push_back(e);
  }
  return out;
}

std::string formatDuration(double s) {
  char b[32];
  if (!(s >= 0.0)) return "-";
  if (s < 10.0) { std::snprintf(b, sizeof b, "%.2f s", s); return b; }
  const int m = static_cast<int>(s / 60.0);
  std::snprintf(b, sizeof b, "%d:%04.1f", m, s - 60.0 * m);
  return b;
}

}  // namespace wezt::library
