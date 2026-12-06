#include "pack_logic.h"

#include <string.h>

namespace shantyman {

static bool lowerAlnum(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }
static bool alnum(char c) { return lowerAlnum(c) || (c >= 'A' && c <= 'Z'); }

std::string normalizeLibraryUrl(const std::string& url) {
  static const char* const scheme = "https://";
  if (url.size() > 200 || url.compare(0, 8, scheme) != 0) return "";
  size_t hostEnd = url.find('/', 8);
  std::string authority = url.substr(8, hostEnd == std::string::npos ? std::string::npos : hostEnd - 8);
  std::string path = hostEnd == std::string::npos ? "/" : url.substr(hostEnd);
  if (authority.empty()) return "";
  std::string host = authority;
  size_t colon = authority.find(':');
  if (colon != std::string::npos) {
    if (authority.substr(colon + 1) != "443") return "";  // port 443 only
    host = authority.substr(0, colon);
  }
  if (host.empty() || host[0] == '.' || host[0] == '-' || host[host.size() - 1] == '.') return "";
  for (char c : host)
    if (!(alnum(c) || c == '.' || c == '-')) return "";  // no user names, no IPv6 brackets
  for (char c : path)
    if ((unsigned char)c <= ' ' || (unsigned char)c >= 0x7f || c == '?' || c == '#' || c == '\\') return "";
  if (path.find("/../") != std::string::npos || path.find("/./") != std::string::npos) return "";
  if (path[path.size() - 1] != '/') path += '/';
  return std::string(scheme) + host + path;
}

bool packIdOk(const std::string& id) {
  if (id.empty() || id.size() > 32 || !lowerAlnum(id[0])) return false;
  for (char c : id)
    if (!(lowerAlnum(c) || c == '_' || c == '-')) return false;
  return true;
}

static bool segmentOk(const std::string& s) {
  if (s.empty() || s.size() > 64 || s[0] == '.') return false;
  for (char c : s)
    if (!(alnum(c) || c == '.' || c == '_' || c == '-')) return false;
  return true;
}

bool packPathOk(const std::string& path) {
  if (path.empty() || path.size() > 160 || path[0] == '/') return false;
  size_t start = 0;
  while (true) {
    size_t slash = path.find('/', start);
    if (!segmentOk(path.substr(start, slash == std::string::npos ? std::string::npos : slash - start))) return false;
    if (slash == std::string::npos) break;
    start = slash + 1;
  }
  std::string name = pathBaseName(path);
  size_t dot = name.rfind('.');
  if (dot == std::string::npos) return false;
  std::string ext = name.substr(dot + 1);
  for (const char* ok : {"mp3", "wav", "ogg", "json", "txt"})
    if (ext == ok) return true;
  return false;
}

std::string pathBaseName(const std::string& path) {
  size_t s = path.rfind('/');
  return s == std::string::npos ? path : path.substr(s + 1);
}

bool sha256HexOk(const std::string& hex) {
  if (hex.size() != 64) return false;
  for (char c : hex)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
  return true;
}

const char* packFolder(const std::string& kind) {
  if (kind == "voice") return "/voices";
  return "";
}

}  // namespace shantyman
