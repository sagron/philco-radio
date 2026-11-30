#pragma once
#include <string>

namespace shantyman {

// Percent-encode everything except RFC 3986 unreserved characters.
// Used to pass a stream URL inside the WiiM's ?command=setPlayerCmd:play:<url> query.
inline std::string urlEncode(const std::string& in) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  out.reserve(in.size() * 3);
  for (unsigned char c : in) {
    bool keep = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                c == '-' || c == '_' || c == '.' || c == '~';
    if (keep) {
      out += (char)c;
    } else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  }
  return out;
}

// WiiM getPlayerStatus returns Title/Artist/Album as hex-encoded UTF-8.
inline std::string hexDecode(const std::string& in) {
  auto val = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  if (in.size() % 2) return in;
  std::string out;
  out.reserve(in.size() / 2);
  for (size_t i = 0; i < in.size(); i += 2) {
    int hi = val(in[i]), lo = val(in[i + 1]);
    if (hi < 0 || lo < 0) return in;  // not hex: return unchanged
    out += (char)((hi << 4) | lo);
  }
  return out;
}

}  // namespace shantyman
