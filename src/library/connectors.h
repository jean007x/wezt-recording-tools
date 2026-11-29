#pragma once
// Partner and online sound libraries.
//
// Two kinds of connector, both built on things the owners of those libraries allow:
//  * Folder connectors (Splice, Soundly, Pro Sound Effects, and any library you add yourself): those services have no public
//    programming interface, but their own apps download sounds as ordinary files. Wezt reads the folder they save to, so you
//    search, audition and place the files you already have the right to use. Nothing is scraped and no login is handled here.
//  * Online connectors with a public, documented API: Freesound (needs a free API key from freesound.org) and Openverse
//    (no key). Results carry the licence and the author, and every sound you use is kept in a credits list.
// Network access goes through io/http_fetch (https only). A key you enter is stored in a private file in your settings folder.
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace wezt::library {

enum class Kind { Folder, Online };

struct Partner {
  std::string id, name, note;
  Kind kind = Kind::Folder;
  std::vector<std::string> defaultFolders;   // tried in order ("~" is the home folder)
  bool needsKey = false;
};
const std::vector<Partner>& partners();
const Partner* findPartner(const std::string& id);
// The first default folder that exists on this computer, or "".
std::string detectFolder(const Partner& p);

struct Settings {
  std::map<std::string, std::string> folders;   // partner id or custom name -> folder
  std::string freesoundKey;
};
std::string settingsPath();                       // "" if no settings folder is known
bool loadSettings(const std::string& path, Settings& out);
bool saveSettings(const std::string& path, const Settings& s);   // private file (owner only) where the system supports it

struct SoundHit {
  std::string source;        // "Freesound" or "Openverse"
  std::string id, name, creator, licence, licenceUrl, previewUrl, pageUrl;
  double seconds = 0;
  bool commercialOk = true, needsCredit = true;
};

using Fetcher = std::function<bool(const std::string& url, const std::vector<std::string>& headers, std::string& body, std::string* error)>;
Fetcher defaultFetcher();                      // https through curl

bool parseFreesound(const std::string& json, std::vector<SoundHit>& out, std::string* error = nullptr);
bool parseOpenverse(const std::string& json, std::vector<SoundHit>& out, std::string* error = nullptr);
bool searchFreesound(const std::string& query, const std::string& apiKey, const Fetcher& fetch, std::vector<SoundHit>& out, std::string* error = nullptr);
bool searchOpenverse(const std::string& query, const Fetcher& fetch, std::vector<SoundHit>& out, std::string* error = nullptr);

// "CC BY 4.0", "CC0", "CC BY-NC" ... from the service's own licence text or address.
std::string licenceShort(const std::string& licence, const std::string& version = {});
// "\"Door slam\" by someone, CC BY 4.0, via Freesound: https://..."
std::string creditLine(const SoundHit& h);

}  // namespace wezt::library
