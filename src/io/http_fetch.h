#pragma once
// Downloads over HTTPS by running the system's curl program (curl.exe ships with Windows 10 and later, and macOS and most
// Linux systems have it). Nothing is linked in and no shell is involved: the program is started with an argument list.
// Only https:// addresses are accepted, redirects stay on https, and there is a time limit and a size limit.
#include <string>
#include <vector>

namespace wezt::io {

struct HttpOptions {
  std::vector<std::string> headers;   // "Name: value"; passed through a private temporary file so a key never shows in the process list
  int timeoutSeconds = 20;
  std::size_t maxBytes = 25u << 20;
};

bool httpUrlAllowed(const std::string& url);          // https, a host, no spaces or control characters
bool curlAvailable(std::string* where = nullptr);
bool httpGetToFile(const std::string& url, const std::string& destPath, std::string* error, const HttpOptions& opt = {});
bool httpGet(const std::string& url, std::string& body, std::string* error, const HttpOptions& opt = {});   // body is capped at 8 MB
std::string urlEncode(const std::string& s);

}  // namespace wezt::io
