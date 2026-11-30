// Partner and online library connectors: response parsing, licences and credits, settings, URL safety, and the curl call
// (run against a stand-in curl program on PATH so no network is needed).
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <sys/stat.h>

#include "io/http_fetch.h"
#include "library/connectors.h"

using namespace wezt;
using namespace wezt::library;
namespace fs = std::filesystem;

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++failures; } } while (0)

static std::string slurp(const std::string& p) { std::ifstream f(p, std::ios::binary); std::ostringstream s; s << f.rdbuf(); return s.str(); }

static const char* kFreesound = R"({"count":2,"next":null,"previous":null,"results":[
 {"id":12345,"name":"door_slam.wav","username":"alice","license":"http://creativecommons.org/licenses/by/4.0/","duration":1.5,
  "previews":{"preview-hq-mp3":"https://cdn.freesound.org/previews/12/12345_1-hq.mp3","preview-lq-mp3":"https://cdn.freesound.org/previews/12/12345_1-lq.mp3"},"url":"https://freesound.org/s/12345/"},
 {"id":2,"name":"rain","username":"bob","license":"Creative Commons 0","duration":30,"previews":{"preview-lq-mp3":"https://cdn.freesound.org/p/2-lq.mp3"},"url":"https://freesound.org/s/2/"},
 {"id":3,"name":"no preview","username":"c","license":"Attribution","duration":1,"previews":{}},
 {"id":4,"name":"evil","username":"d","license":"Attribution","duration":1,"previews":{"preview-hq-mp3":"http://insecure.example/x.mp3"}},
 {"id":5,"name":"nc sound","username":"e","license":"Attribution NonCommercial","duration":2,"previews":{"preview-hq-mp3":"https://cdn.freesound.org/p/5.mp3"}}]})";

static const char* kOpenverse = R"({"result_count":2,"results":[
 {"id":"abc-1","title":"Birdsong","creator":"Carol","license":"by","license_version":"4.0","license_url":"https://creativecommons.org/licenses/by/4.0/","url":"https://files.example.org/bird.mp3","foreign_landing_url":"https://example.org/bird","duration":4500},
 {"id":"abc-2","title":"Drone","creator":"Dan","license":"cc0","license_version":"1.0","url":"https://files.example.org/drone.mp3","duration":12000},
 {"id":"abc-3","title":"Noncomm","creator":"Eve","license":"by-nc","license_version":"3.0","url":"https://files.example.org/n.mp3"}]})";

static void testParsing() {
  std::vector<SoundHit> h;
  std::string err;
  CHECK(parseFreesound(kFreesound, h, &err));
  CHECK(h.size() == 3);                                   // the one without a preview and the http:// one are dropped
  CHECK(h[0].id == "12345" && h[0].name == "door_slam.wav" && h[0].creator == "alice" && h[0].licence == "CC BY 4.0" && h[0].seconds == 1.5);
  CHECK(h[0].previewUrl.find("-hq.mp3") != std::string::npos && h[0].commercialOk && h[0].needsCredit);
  CHECK(h[1].licence == "CC0" && !h[1].needsCredit && h[1].previewUrl.find("lq") != std::string::npos);   // falls back to the small preview
  CHECK(h[2].licence == "CC BY-NC" && !h[2].commercialOk);
  CHECK(!parseFreesound("not json", h, &err) && !err.empty());
  CHECK(!parseFreesound(R"({"detail":"Invalid token."})", h, &err) && err.find("Invalid token") != std::string::npos);
  CHECK(!parseFreesound(R"({"results":5})", h, &err));
  CHECK(parseFreesound(R"({"results":[]})", h, &err) && h.empty());

  CHECK(parseOpenverse(kOpenverse, h, &err) && h.size() == 3);
  CHECK(h[0].name == "Birdsong" && h[0].creator == "Carol" && h[0].licence == "CC BY 4.0" && h[0].seconds == 4.5 && h[0].pageUrl == "https://example.org/bird");
  CHECK(h[1].licence == "CC0" && !h[1].needsCredit);
  CHECK(h[2].licence == "CC BY-NC 3.0" && !h[2].commercialOk);
  CHECK(!parseOpenverse(R"({"detail":"rate limited"})", h, &err) && err.find("rate limited") != std::string::npos);

  CHECK(licenceShort("Attribution") == "CC BY" && licenceShort("Creative Commons 0") == "CC0");
  CHECK(licenceShort("http://creativecommons.org/licenses/by-nc/3.0/") == "CC BY-NC 3.0");
  CHECK(licenceShort("http://creativecommons.org/licenses/by-sa/4.0/") == "CC BY-SA 4.0");
  CHECK(licenceShort("http://creativecommons.org/publicdomain/zero/1.0/") == "CC0");
  CHECK(licenceShort("something custom") == "something custom");

  CHECK(parseFreesound(kFreesound, h, &err));
  CHECK(creditLine(h[0]) == "\"door_slam.wav\" by alice, CC BY 4.0, via Freesound: https://freesound.org/s/12345/");
}

static void testSearch() {
  std::string seenUrl; std::vector<std::string> seenHeaders;
  Fetcher fake = [&](const std::string& url, const std::vector<std::string>& hd, std::string& body, std::string* err) { seenUrl = url; seenHeaders = hd; body = kFreesound; (void)err; return true; };
  std::vector<SoundHit> h; std::string err;
  CHECK(searchFreesound("door slam & more", "KEY123", fake, h, &err) && h.size() == 3);
  CHECK(seenUrl.rfind("https://freesound.org/", 0) == 0 && seenUrl.find("door%20slam%20%26%20more") != std::string::npos);
  CHECK(seenUrl.find("KEY123") == std::string::npos);                          // the key is not in the address
  CHECK(seenHeaders.size() == 1 && seenHeaders[0] == "Authorization: Token KEY123");
  CHECK(!searchFreesound("x", "", fake, h, &err) && err.find("API key") != std::string::npos);   // no key: refuses before going online
  CHECK(!searchFreesound("", "K", fake, h, &err));
  Fetcher offline = [](const std::string&, const std::vector<std::string>&, std::string&, std::string* e) { if (e) *e = "cannot find the server"; return false; };
  CHECK(!searchFreesound("x", "K", offline, h, &err) && err == "cannot find the server");
  Fetcher ov = [&](const std::string& url, const std::vector<std::string>& hd, std::string& body, std::string*) { seenUrl = url; seenHeaders = hd; body = kOpenverse; return true; };
  CHECK(searchOpenverse("bird song", ov, h, &err) && h.size() == 3 && seenUrl.rfind("https://api.openverse.org/", 0) == 0 && seenHeaders.empty());
}

static void testSettings() {
  const std::string p = "/tmp/wezt_connectors_settings.txt";
  Settings s;
  s.folders["splice"] = "/home/u/Splice";
  s.folders["bad=name"] = "/x";                      // a name with '=' cannot be stored
  s.freesoundKey = "AbC123xyz";
  CHECK(saveSettings(p, s));
  struct stat st{};
  CHECK(stat(p.c_str(), &st) == 0 && (st.st_mode & 077) == 0);   // only the owner can read it (it holds a key)
  Settings back;
  CHECK(loadSettings(p, back) && back.folders.size() == 1 && back.folders["splice"] == "/home/u/Splice" && back.freesoundKey == "AbC123xyz");
  { std::ofstream f(p); f << "freesoundKey=abc def;rm -rf\nfolder.x=\nfolder.y=/y\ngarbage\n"; }
  CHECK(loadSettings(p, back) && back.freesoundKey == "abc" && back.folders.count("x") == 0 && back.folders["y"] == "/y");
  CHECK(!loadSettings("/nonexistent/c.txt", back));
  // partners
  CHECK(findPartner("splice") && findPartner("splice")->kind == Kind::Folder && findPartner("freesound")->needsKey && !findPartner("openverse")->needsKey && !findPartner("nope"));
  const fs::path home = "/tmp/wezt_home_test";
  fs::remove_all(home); fs::create_directories(home / "Splice");
  setenv("HOME", home.c_str(), 1);
  CHECK(detectFolder(*findPartner("splice")) == (home / "Splice").string());
  fs::remove_all(home / "Splice");
  CHECK(detectFolder(*findPartner("splice")).empty() && detectFolder(*findPartner("soundly")).empty());
}

static void testHttp() {
  using namespace wezt::io;
  CHECK(httpUrlAllowed("https://freesound.org/apiv2/search/?query=a"));
  CHECK(!httpUrlAllowed("http://freesound.org/x") && !httpUrlAllowed("file:///etc/passwd") && !httpUrlAllowed("ftp://x.org/a"));
  CHECK(!httpUrlAllowed("https://") && !httpUrlAllowed("https://user:pw@evil.org/") && !httpUrlAllowed("https://a.org/a b") && !httpUrlAllowed("https://a.org/\"x") && !httpUrlAllowed("https://-evil.org/"));
  CHECK(urlEncode("a b&c/é") == "a%20b%26c%2F%C3%A9");
  std::string err;
  CHECK(!httpGetToFile("http://example.org/x", "/tmp/wezt_h.bin", &err) && err.find("https") != std::string::npos);
  HttpOptions bad; bad.headers = {"X: y\r\nInjected: 1"};
  fs::remove_all("/tmp/wezt_fakebin"); fs::create_directories("/tmp/wezt_fakebin");
  // a stand-in curl: records its arguments and the header file, writes the "download", and fails for URLs containing "fail"
  {
    std::ofstream f("/tmp/wezt_fakebin/curl");
    f << "#!/bin/sh\nout=''; hdr=''; prev=''; last=''\nfor a in \"$@\"; do\n  if [ \"$prev\" = '--output' ]; then out=\"$a\"; fi\n  if [ \"$prev\" = '--header' ]; then hdr=\"${a#@}\"; fi\n  prev=\"$a\"; last=\"$a\"\ndone\n"
         "echo \"$@\" > /tmp/wezt_fakebin/args.txt\n[ -n \"$hdr\" ] && cp \"$hdr\" /tmp/wezt_fakebin/headers.txt && ls -l \"$hdr\" | cut -c1-10 > /tmp/wezt_fakebin/hdrmode.txt\n"
         "case \"$last\" in *fail*) exit 22;; *slow*) exit 28;; esac\nprintf 'FAKE %s' \"$last\" > \"$out\"\nexit 0\n";
  }
  chmod("/tmp/wezt_fakebin/curl", 0755);
  const std::string oldPath = std::getenv("PATH");
  setenv("PATH", ("/tmp/wezt_fakebin:" + oldPath).c_str(), 1);
  std::string where;
  CHECK(curlAvailable(&where) && where == "/tmp/wezt_fakebin/curl");
  HttpOptions o; o.headers = {"Authorization: Token SECRET9"};
  std::string body;
  CHECK(httpGet("https://example.org/a?q=1", body, &err, o) && body == "FAKE https://example.org/a?q=1");
  const std::string args = slurp("/tmp/wezt_fakebin/args.txt");
  CHECK(args.find("SECRET9") == std::string::npos);                              // the key is not on the command line
  CHECK(slurp("/tmp/wezt_fakebin/headers.txt").find("Authorization: Token SECRET9") != std::string::npos);
  CHECK(slurp("/tmp/wezt_fakebin/hdrmode.txt").find("-rw-------") == 0);                // the header file is private
  CHECK(!fs::exists("/tmp/wezt_dl/x.mp3.hdr") && args.find("--proto =https") != std::string::npos && args.find("--max-time 20") != std::string::npos && args.find("--max-filesize") != std::string::npos);
  CHECK(httpGetToFile("https://example.org/s.mp3", "/tmp/wezt_dl/x.mp3", &err) && slurp("/tmp/wezt_dl/x.mp3") == "FAKE https://example.org/s.mp3");
  CHECK(!fs::exists("/tmp/wezt_dl/x.mp3.part") && !fs::exists("/tmp/wezt_dl/x.mp3.hdr"));
  CHECK(!httpGetToFile("https://example.org/fail", "/tmp/wezt_dl/y.mp3", &err) && err.find("refused") != std::string::npos && !fs::exists("/tmp/wezt_dl/y.mp3"));
  CHECK(!httpGetToFile("https://example.org/slow", "/tmp/wezt_dl/z.mp3", &err) && err.find("too long") != std::string::npos);
  CHECK(!httpGetToFile("https://example.org/a", "/tmp/wezt_dl/w.mp3", &err, bad) && err == "bad header");
  // the default fetcher goes through the same path
  CHECK(defaultFetcher()("https://example.org/q", {}, body, &err) && body == "FAKE https://example.org/q");
  // no curl at all
  fs::remove("/tmp/wezt_fakebin/curl");
  setenv("PATH", "/nonexistent_dir", 1);
  CHECK(!curlAvailable() && !httpGet("https://example.org/a", body, &err) && err.find("curl") != std::string::npos);
  setenv("PATH", oldPath.c_str(), 1);
}

int main() {
  testParsing();
  testSearch();
  testSettings();
  testHttp();
  if (failures) { std::printf("%d failure(s)\n", failures); return 1; }
  std::printf("connectors tests passed\n");
  return 0;
}
