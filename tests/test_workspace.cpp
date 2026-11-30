#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#include "library/workspace.h"

using namespace wezt::library;
namespace fs = std::filesystem;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

static void put32(std::vector<unsigned char>& v, std::uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back(static_cast<unsigned char>(x >> (8 * i))); }
static void put16(std::vector<unsigned char>& v, std::uint16_t x) { v.push_back(static_cast<unsigned char>(x)); v.push_back(static_cast<unsigned char>(x >> 8)); }
static void tag(std::vector<unsigned char>& v, const char* t) { v.insert(v.end(), t, t + 4); }

// A WAV file with `frames` frames of silence. tag 1 PCM, 3 float; extensible wraps the tag in a WAVE_FORMAT_EXTENSIBLE header.
static void writeWav(const std::string& path, int ch, int rate, int bits, std::uint32_t frames, int fmtTag = 1, bool extensible = false, bool extraChunk = false, bool truncate = false) {
  std::vector<unsigned char> b;
  tag(b, "RIFF"); put32(b, 0); tag(b, "WAVE");
  if (extraChunk) { tag(b, "LIST"); put32(b, 5); for (int i = 0; i < 5; ++i) b.push_back('x'); b.push_back(0); }   // odd length: padded to even
  tag(b, "fmt "); put32(b, extensible ? 40 : 16);
  put16(b, extensible ? 0xFFFE : static_cast<std::uint16_t>(fmtTag)); put16(b, static_cast<std::uint16_t>(ch)); put32(b, static_cast<std::uint32_t>(rate));
  put32(b, static_cast<std::uint32_t>(rate * ch * bits / 8)); put16(b, static_cast<std::uint16_t>(ch * bits / 8)); put16(b, static_cast<std::uint16_t>(bits));
  if (extensible) { put16(b, 22); put16(b, static_cast<std::uint16_t>(bits)); put32(b, 3); put16(b, static_cast<std::uint16_t>(fmtTag)); for (int i = 0; i < 14; ++i) b.push_back(0); }
  tag(b, "data");
  const std::uint32_t bytes = frames * static_cast<std::uint32_t>(ch * bits / 8);
  put32(b, truncate ? bytes * 4 : bytes);          // a header that claims more than the file holds
  b.insert(b.end(), bytes, 0);
  std::ofstream f(path, std::ios::binary); f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

static void writeAiff(const std::string& path, int ch, double rate, int bits, std::uint32_t frames) {
  std::vector<unsigned char> b;
  auto be32 = [&](std::uint32_t x) { for (int i = 3; i >= 0; --i) b.push_back(static_cast<unsigned char>(x >> (8 * i))); };
  auto be16 = [&](std::uint16_t x) { b.push_back(static_cast<unsigned char>(x >> 8)); b.push_back(static_cast<unsigned char>(x)); };
  tag(b, "FORM"); be32(0); tag(b, "AIFF");
  tag(b, "COMM"); be32(18); be16(static_cast<std::uint16_t>(ch)); be32(frames); be16(static_cast<std::uint16_t>(bits));
  int e = 0; double m = std::frexp(rate, &e);               // rate = m * 2^e with m in [0.5, 1)
  const std::uint64_t mant = static_cast<std::uint64_t>(std::ldexp(m, 64));
  be16(static_cast<std::uint16_t>(e - 1 + 16383));
  for (int i = 7; i >= 0; --i) b.push_back(static_cast<unsigned char>(mant >> (8 * i)));
  tag(b, "SSND"); be32(8 + frames * ch * bits / 8); be32(0); be32(0);
  b.insert(b.end(), frames * ch * bits / 8, 0);
  std::ofstream f(path, std::ios::binary); f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

int main() {
  const std::string root = (fs::temp_directory_path() / "wezt_workspace_test").string();
  fs::remove_all(root);
  fs::create_directories(root + "/kicks/deep");
  fs::create_directories(root + "/loops");

  // headers
  WsEntry e;
  writeWav(root + "/a.wav", 2, 48000, 24, 96000);
  CHECK(readAudioInfo(root + "/a.wav", e) && e.known && e.channels == 2 && e.rate == 48000 && e.bits == 24 && std::fabs(e.seconds - 2.0) < 1e-9 && !e.floating);
  WsEntry f32;
  writeWav(root + "/f.wav", 1, 44100, 32, 22050, 3);
  CHECK(readAudioInfo(root + "/f.wav", f32) && f32.floating && f32.channels == 1 && std::fabs(f32.seconds - 0.5) < 1e-9);
  WsEntry ext;
  writeWav(root + "/x.wav", 2, 96000, 32, 96000, 3, true, true);   // extensible, with an odd-sized chunk in front
  CHECK(readAudioInfo(root + "/x.wav", ext) && ext.floating && ext.rate == 96000 && std::fabs(ext.seconds - 1.0) < 1e-9);
  WsEntry cut;
  writeWav(root + "/cut.wav", 2, 48000, 16, 48000, 1, false, false, true);   // the data chunk claims four times what is there
  CHECK(readAudioInfo(root + "/cut.wav", cut) && std::fabs(cut.seconds - 1.0) < 1e-9);
  WsEntry ai;
  writeAiff(root + "/b.aiff", 2, 44100.0, 16, 44100);
  CHECK(readAudioInfo(root + "/b.aiff", ai) && ai.channels == 2 && ai.rate == 44100.0 && ai.bits == 16 && std::fabs(ai.seconds - 1.0) < 1e-9);
  WsEntry ai96;
  writeAiff(root + "/c.aif", 1, 96000.0, 24, 9600);
  CHECK(readAudioInfo(root + "/c.aif", ai96) && ai96.rate == 96000.0 && std::fabs(ai96.seconds - 0.1) < 1e-9);
  // damaged, wrong, missing
  { std::ofstream g(root + "/junk.wav", std::ios::binary); g << "not a wav file at all"; }
  { std::ofstream g(root + "/empty.wav", std::ios::binary); }
  { std::ofstream g(root + "/short.wav", std::ios::binary); g.write("RIFF\0\0\0\0WAVEfmt ", 16); }
  { std::ofstream g(root + "/mp3like.mp3", std::ios::binary); g << "ID3xxxxxxxxxxxxxxxx"; }
  WsEntry bad;
  CHECK(!readAudioInfo(root + "/junk.wav", bad) && !readAudioInfo(root + "/empty.wav", bad) && !readAudioInfo(root + "/short.wav", bad) && !readAudioInfo(root + "/missing.wav", bad));
  CHECK(!readAudioInfo(root + "/mp3like.mp3", bad) && !bad.known);
  writeWav(root + "/alaw.wav", 1, 8000, 8, 800, 6);   // a-law: not something the header reader claims to understand
  CHECK(!readAudioInfo(root + "/alaw.wav", bad));

  // scan: kicks, loops, depth, duplicates
  writeWav(root + "/kicks/Kick 01.wav", 1, 48000, 24, 12000);
  writeWav(root + "/kicks/deep/Kick Deep.wav", 2, 48000, 24, 24000);
  writeWav(root + "/loops/Loop 120.wav", 2, 44100, 16, 44100 * 8);
  writeWav(root + "/loops/Loop 90.wav", 2, 44100, 16, 44100 * 10);
  { std::ofstream g(root + "/loops/notes.txt"); g << "not audio"; }
  auto all = scanWorkspace({root, root, root + "/kicks", root + "/nope"});
  CHECK(all.size() == 15);                                    // 11 files at the top (damaged ones are listed too) and 4 below; the repeated folders count once, the .txt not at all
  for (std::size_t i = 1; i < all.size(); ++i) { std::string p = all[i - 1].name, q = all[i].name; for (auto& ch : p) ch = static_cast<char>(std::tolower(ch)); for (auto& ch : q) ch = static_cast<char>(std::tolower(ch)); CHECK(p <= q); }
  CHECK(scanWorkspace({root}, 3).size() == 3);                // the cap
  CHECK(scanWorkspace({root + "/kicks"}, 100, 0).size() == 1);   // depth 0: only the folder itself, not kicks/deep
  CHECK(scanWorkspace({}).empty() && scanWorkspace({"/definitely/not/here"}).empty());

  // filter
  auto hits = [&](const char* q) { return filterWorkspace(all, q).size(); };
  CHECK(hits("") == all.size());
  CHECK(hits("kick") == 2 && hits("KICK deep") == 1 && hits("kick loop") == 0);
  CHECK(hits("loops") == 2);                                  // the folder name counts
  CHECK(hits("len>7") == 2 && hits("len>9") == 1 && hits("len<0.3") == 2);   // 0.25 s kick and 0.1 s clip
  CHECK(hits("rate=44100") >= 3 && hits("rate=48000") >= 4);
  CHECK(hits("mono kick") == 1 && hits("stereo kick") == 1 && hits("ch=2 loop") == 2);
  CHECK(hits("len>banana") == 0);                             // an unreadable number is just a word that matches nothing
  CHECK(hits("len>") == 0 && hits(">5") == 0 && hits("   ") == all.size());
  CHECK(hits("mp3like") == 1 && hits("mp3like len>1") == 0);   // a file with no header cannot match a header filter

  // sort
  auto v = all;
  sortWorkspace(v, WsSort::Length, false);
  CHECK(v.front().name == "Loop 90" && v[1].name == "Loop 120");
  sortWorkspace(v, WsSort::Length, true);
  CHECK(v.front().seconds <= v[1].seconds && v.back().name == "Loop 90");
  sortWorkspace(v, WsSort::Size, false);
  CHECK(v.front().bytes >= v[1].bytes);
  sortWorkspace(v, WsSort::Rate, true);
  CHECK(v.front().rate <= v.back().rate);
  sortWorkspace(v, WsSort::Channels, true);
  CHECK(v.front().channels <= v.back().channels);
  sortWorkspace(v, WsSort::Name, false);
  CHECK(v.front().name == "x" && v.back().name == "a");

  CHECK(formatDuration(0.37) == "0.37 s" && formatDuration(62.5) == "1:02.5" && formatDuration(600) == "10:00.0" && formatDuration(-1) == "-");

  fs::remove_all(root);
  if (g_fail) { std::fprintf(stderr, "workspace tests FAILED (%d)\n", g_fail); return 1; }
  std::printf("workspace tests passed\n");
  return 0;
}
