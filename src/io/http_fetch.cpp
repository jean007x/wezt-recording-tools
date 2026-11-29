#include "io/http_fetch.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <ctime>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace wezt::io {
namespace fs = std::filesystem;

bool httpUrlAllowed(const std::string& url) {
  if (url.size() < 12 || url.size() > 4096 || url.compare(0, 8, "https://") != 0) return false;
  for (unsigned char c : url) if (c <= 32 || c == 127 || c == '"' || c == '\\') return false;
  const auto hostEnd = url.find_first_of("/?#", 8);
  const std::string host = url.substr(8, hostEnd == std::string::npos ? std::string::npos : hostEnd - 8);
  return !host.empty() && host.find('@') == std::string::npos && host[0] != '-' && host[0] != '.';   // no user:pass@ tricks
}

std::string urlEncode(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string o;
  for (unsigned char c : s) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') o += static_cast<char>(c);
    else { o += '%'; o += hex[c >> 4]; o += hex[c & 15]; }
  }
  return o;
}

bool curlAvailable(std::string* where) {
#if defined(_WIN32)
  wchar_t buf[MAX_PATH];
  const DWORD n = SearchPathW(nullptr, L"curl.exe", nullptr, MAX_PATH, buf, nullptr);
  if (n == 0 || n >= MAX_PATH) return false;
  if (where) { std::wstring w(buf, n); where->assign(w.begin(), w.end()); }
  return true;
#else
  const char* path = std::getenv("PATH");
  if (!path) return false;
  std::string p = path, item;
  for (std::size_t i = 0; i <= p.size(); ++i) {
    if (i == p.size() || p[i] == ':') {
      if (!item.empty()) {
        const auto cand = fs::path(item) / "curl";
        std::error_code ec;
        if (fs::is_regular_file(cand, ec) && access(cand.c_str(), X_OK) == 0) { if (where) *where = cand.string(); return true; }
      }
      item.clear();
    } else item += p[i];
  }
  return false;
#endif
}

namespace {
const char* curlWhy(int code) {
  switch (code) {
    case 6: return "cannot find the server (are you online?)";
    case 7: return "cannot connect to the server";
    case 22: return "the server refused the request (check the key, or the address)";
    case 28: return "the server took too long";
    case 35: case 51: case 58: case 60: return "the secure connection failed";
    case 63: return "the file is larger than the limit";
    default: return "the download failed";
  }
}
}  // namespace

bool httpGetToFile(const std::string& url, const std::string& dest, std::string* err, const HttpOptions& opt) {
  auto fail = [&](const std::string& m) { if (err) *err = m; return false; };
  if (!httpUrlAllowed(url)) return fail("only https:// addresses are allowed");
  std::string curl;
  if (!curlAvailable(&curl)) return fail("the curl program was not found (it comes with Windows 10 and later and macOS)");
  std::error_code ec;
  if (!fs::path(dest).parent_path().empty()) fs::create_directories(fs::path(dest).parent_path(), ec);
  const std::string part = dest + ".part", hdr = dest + ".hdr";
  std::vector<std::string> args = {"--silent", "--show-error", "--fail", "--location", "--proto", "=https", "--proto-redir", "=https",
                                   "--max-time", std::to_string(std::max(1, opt.timeoutSeconds)), "--max-filesize", std::to_string(opt.maxBytes),
                                   "--output", part};
  for (const auto& h : opt.headers) if (h.find_first_of("\r\n") != std::string::npos) return fail("bad header");
  if (!opt.headers.empty()) {
    {
#if !defined(_WIN32)
      const int fd = ::open(hdr.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
      if (fd < 0) return fail("cannot write a temporary file");
      std::string text;
      for (const auto& h : opt.headers) text += h + "\n";
      const bool okw = ::write(fd, text.data(), text.size()) == static_cast<long>(text.size());
      ::close(fd);
      if (!okw) return fail("cannot write a temporary file");
#else
      std::ofstream f(hdr, std::ios::trunc);
      if (!f) return fail("cannot write a temporary file");
      for (const auto& h : opt.headers) f << h << "\n";
#endif
    }
    args.push_back("--header"); args.push_back("@" + hdr);
  }
  args.push_back(url);
  int code = -1;
#if defined(_WIN32)
  auto quote = [](const std::string& a) { std::string q = "\""; for (char c : a) { if (c == '"') q += "\\\""; else q += c; } return q + "\""; };
  std::string cmd = quote(curl);
  for (const auto& a : args) cmd += " " + quote(a);
  std::wstring wcmd;
  {
    const int n = MultiByteToWideChar(CP_UTF8, 0, cmd.c_str(), static_cast<int>(cmd.size()), nullptr, 0);
    wcmd.resize(static_cast<std::size_t>(n > 0 ? n : 0));
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, cmd.c_str(), static_cast<int>(cmd.size()), wcmd.data(), n);
  }
  STARTUPINFOW si{}; si.cb = sizeof si; si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi{};
  if (CreateProcessW(nullptr, wcmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
    WaitForSingleObject(pi.hProcess, static_cast<DWORD>((opt.timeoutSeconds + 10) * 1000));
    DWORD ex = 1;
    if (!GetExitCodeProcess(pi.hProcess, &ex) || ex == STILL_ACTIVE) { TerminateProcess(pi.hProcess, 1); ex = 28; }
    code = static_cast<int>(ex);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
  }
#else
  const pid_t pid = fork();
  if (pid < 0) { fs::remove(hdr, ec); return fail("cannot start curl"); }
  if (pid == 0) {
    const int dn = ::open("/dev/null", O_RDWR);
    if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); }
    std::vector<char*> av;
    av.push_back(const_cast<char*>(curl.c_str()));
    for (auto& a : args) av.push_back(const_cast<char*>(a.c_str()));
    av.push_back(nullptr);
    execv(curl.c_str(), av.data());   // no shell involved
    _exit(127);
  }
  int status = 0;
  while (waitpid(pid, &status, 0) < 0) { if (errno != EINTR) break; }
  code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
  fs::remove(hdr, ec);
  if (code != 0) { fs::remove(part, ec); return fail(curlWhy(code)); }
  fs::rename(part, dest, ec);
  if (ec) { fs::remove(part, ec); return fail("cannot save the download"); }
  return true;
}

bool httpGet(const std::string& url, std::string& body, std::string* err, const HttpOptions& opt) {
  static std::atomic<unsigned> counter{0};
  std::error_code ec;
  const std::string tmp = (fs::temp_directory_path(ec) / ("wezt_http_" + std::to_string(counter++) + "_" + std::to_string(static_cast<unsigned long long>(std::time(nullptr))) + ".tmp")).string();
  HttpOptions o = opt;
  o.maxBytes = std::min<std::size_t>(o.maxBytes, 8u << 20);
  if (!httpGetToFile(url, tmp, err, o)) return false;
  std::ifstream f(tmp, std::ios::binary);
  std::ostringstream ss; ss << f.rdbuf();
  body = ss.str();
  fs::remove(tmp, ec);
  return true;
}

}  // namespace wezt::io
