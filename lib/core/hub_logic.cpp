#include "hub_logic.h"

#include <ctype.h>
#include <string.h>

namespace shantyman {

std::string cookieValue(const std::string& h, const char* name) {
  size_t n = strlen(name), i = 0;
  while (i < h.size()) {
    while (i < h.size() && (h[i] == ' ' || h[i] == ';')) i++;
    size_t e = h.find(';', i);
    if (e == std::string::npos) e = h.size();
    if (h.compare(i, n, name) == 0 && i + n < h.size() && h[i + n] == '=') return h.substr(i + n + 1, e - i - n - 1);
    i = e + 1;
  }
  return "";
}

bool validName(const std::string& s) {
  if (s.empty() || s.size() > 32) return false;
  for (unsigned char c : s)
    if (c < 0x20 || c == '"' || c == '\\' || c == 0x7f) return false;
  return s.front() != ' ' && s.back() != ' ';
}

bool validPassword(const std::string& s) { return s.size() >= 6 && s.size() <= 128; }

std::vector<uint32_t> mergeFavorites(const std::vector<std::vector<uint32_t>>& lists) {
  std::vector<uint32_t> out;
  for (auto& l : lists)
    for (uint32_t k : l) {
      bool have = false;
      for (uint32_t o : out) have |= o == k;
      if (!have) out.push_back(k);
    }
  return out;
}

bool toggleFavorite(std::vector<uint32_t>& list, uint32_t khz, size_t cap) {
  for (size_t i = 0; i < list.size(); i++)
    if (list[i] == khz) {
      list.erase(list.begin() + i);
      return false;
    }
  if (list.size() >= cap) list.erase(list.begin());
  list.push_back(khz);
  return true;
}

std::string toHex(const uint8_t* p, size_t n) {
  static const char* h = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; i++) {
    s += h[p[i] >> 4];
    s += h[p[i] & 15];
  }
  return s;
}

bool sameSecret(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  unsigned char d = 0;
  for (size_t i = 0; i < a.size(); i++) d |= (unsigned char)(a[i] ^ b[i]);
  return d == 0;
}

std::string pathOnly(const std::string& uri) {
  size_t q = uri.find('?');
  return q == std::string::npos ? uri : uri.substr(0, q);
}

bool queryHasKey(const std::string& uri, const char* key) {
  size_t q = uri.find('?');
  if (q == std::string::npos) return false;
  size_t n = strlen(key), i = q + 1;
  while (i <= uri.size()) {
    size_t e = uri.find('&', i);
    if (e == std::string::npos) e = uri.size();
    if (e - i >= n && uri.compare(i, n, key) == 0 && (i + n == e || uri[i + n] == '=')) return true;
    i = e + 1;
  }
  return false;
}

std::string queryParam(const std::string& uri, const char* key) {
  size_t q = uri.find('?');
  if (q == std::string::npos) return "";
  size_t n = strlen(key), i = q + 1;
  while (i < uri.size()) {
    size_t e = uri.find('&', i);
    if (e == std::string::npos) e = uri.size();
    if (uri.compare(i, n, key) == 0 && i + n < e && uri[i + n] == '=') {
      std::string v, raw = uri.substr(i + n + 1, e - i - n - 1);
      for (size_t k = 0; k < raw.size(); k++) {
        if (raw[k] == '+') v += ' ';
        else if (raw[k] == '%' && k + 2 < raw.size() && isxdigit((unsigned char)raw[k + 1]) && isxdigit((unsigned char)raw[k + 2])) {
          v += (char)strtol(raw.substr(k + 1, 2).c_str(), nullptr, 16);
          k += 2;
        } else v += raw[k];
      }
      return v;
    }
    i = e + 1;
  }
  return "";
}

}  // namespace shantyman

namespace shantyman {

std::string deviceName(const std::string& ua) {
  auto has = [&](const char* s) { return ua.find(s) != std::string::npos; };
  if (ua.empty()) return "Unknown device";
  const char* browser = has("Edg/") ? "Edge" : has("OPR/") ? "Opera" : has("SamsungBrowser") ? "Samsung Internet"
                        : has("Firefox/") || has("FxiOS") ? "Firefox" : has("CriOS") || has("Chrome/") ? "Chrome"
                        : has("Safari/") ? "Safari" : has("curl/") ? "curl" : "Browser";
  const char* os = has("iPhone") ? "iPhone" : has("iPad") ? "iPad" : has("Android") ? "Android"
                   : has("Windows") ? "Windows" : has("Mac OS X") || has("Macintosh") ? "Mac"
                   : has("CrOS") ? "Chromebook" : has("Linux") ? "Linux" : "";
  return *os ? std::string(browser) + " on " + os : browser;
}

}  // namespace shantyman

namespace shantyman {

bool plainPath(const std::string& p) {
  if (p.empty() || p[0] != '/') return false;
  for (size_t i = 0; i < p.size(); i++) {
    unsigned char c = p[i];
    if (c < 0x20 || c == 0x7f || c == '%' || c == '\\') return false;
    if (c == '/' && i + 1 < p.size() && (p[i + 1] == '/' || p[i + 1] == '.')) return false;
  }
  return true;
}

bool publicAssetPath(const std::string& p) {
  if (!plainPath(p)) return false;
  static const char* const pages[] = {"/display.html", "/index.html", "/manifest.json", "/display-manifest.json", "/static.wav", nullptr};
  for (const char* const* x = pages; *x; x++)
    if (p == *x) return true;
  auto endsWith = [&](const char* e) {
    size_t n = strlen(e);
    return p.size() > n && p.compare(p.size() - n, n, e) == 0;
  };
  auto simple = [](const std::string& name) {  // one path segment: letters, digits, - and _ before the extension
    size_t dot = name.rfind('.');
    if (dot == 0 || dot == std::string::npos) return false;
    for (size_t i = 0; i < dot; i++)
      if (!isalnum((unsigned char)name[i]) && name[i] != '-' && name[i] != '_') return false;
    return true;
  };
  // Top-level scripts, styles and icons.
  if (p.find('/', 1) == std::string::npos && simple(p.substr(1)) &&
      (endsWith(".js") || endsWith(".css") || endsWith(".svg") || endsWith(".png") || endsWith(".ico")))
    return true;
  // Announcement clips: /announce/<id>.mp3 and the custom recordings.
  for (const char* dir : {"/announce/", "/announce/custom/"}) {
    size_t n = strlen(dir);
    if (p.compare(0, n, dir) == 0 && p.find('/', n) == std::string::npos && simple(p.substr(n)) &&
        (endsWith(".mp3") || endsWith(".wav")))
      return true;
  }
  return false;
}

bool validProfileId(const std::string& id) {
  if (id.size() != 9 || id[0] != 'p') return false;
  for (size_t i = 1; i < id.size(); i++)
    if (!isdigit((unsigned char)id[i]) && (id[i] < 'a' || id[i] > 'f')) return false;
  return true;
}

bool validHexColor(const std::string& c) {
  if (c.size() != 7 || c[0] != '#') return false;
  for (size_t i = 1; i < 7; i++)
    if (!isxdigit((unsigned char)c[i])) return false;
  return true;
}

bool crossSiteApiRequest(const std::string& site, const std::string& mode) {
  return site == "cross-site" || site == "same-site" || mode == "navigate";
}

bool sameOrigin(const std::string& origin, const std::string& host) {
  if (origin.empty()) return true;  // not a browser cross-site request (curl, the renewal script)
  if (host.empty()) return false;
  std::string want = "https://" + host;
  if (origin.size() != want.size()) return false;
  for (size_t i = 0; i < want.size(); i++)
    if (tolower((unsigned char)origin[i]) != tolower((unsigned char)want[i])) return false;
  return true;
}

bool validPin(const std::string& pin) {
  if (pin.size() < 4 || pin.size() > 8) return false;
  for (char c : pin)
    if (c < '0' || c > '9') return false;
  return true;
}

}  // namespace shantyman
