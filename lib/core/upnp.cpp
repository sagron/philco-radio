#include "upnp.h"

#include <ctype.h>

#include <algorithm>
#include <stdlib.h>
#include <string.h>

namespace shantyman {

std::string xmlUnescape(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] != '&') {
      out += s[i];
      continue;
    }
    size_t semi = s.find(';', i);
    if (semi == std::string::npos || semi - i > 10) {
      out += s[i];
      continue;
    }
    std::string ent = s.substr(i + 1, semi - i - 1);
    if (ent == "lt") out += '<';
    else if (ent == "gt") out += '>';
    else if (ent == "amp") out += '&';
    else if (ent == "quot") out += '"';
    else if (ent == "apos") out += '\'';
    else if (!ent.empty() && ent[0] == '#') {
      unsigned long cp = ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X') ? strtoul(ent.c_str() + 2, nullptr, 16)
                                                                            : strtoul(ent.c_str() + 1, nullptr, 10);
      // UTF-8 encode
      if (cp < 0x80) out += (char)cp;
      else if (cp < 0x800) { out += (char)(0xC0 | (cp >> 6)); out += (char)(0x80 | (cp & 0x3F)); }
      else if (cp < 0x10000) { out += (char)(0xE0 | (cp >> 12)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
      else { out += (char)(0xF0 | (cp >> 18)); out += (char)(0x80 | ((cp >> 12) & 0x3F)); out += (char)(0x80 | ((cp >> 6) & 0x3F)); out += (char)(0x80 | (cp & 0x3F)); }
    } else {
      out += s.substr(i, semi - i + 1);  // unknown entity: keep as is
    }
    i = semi;
  }
  return out;
}

std::string xmlEscape(const std::string& s) {
  std::string out;
  for (char c : s) {
    switch (c) {
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '&': out += "&amp;"; break;
      case '"': out += "&quot;"; break;
      default: out += c;
    }
  }
  return out;
}

// Find "<tag" followed by '>', ' ', '/' or whitespace, from `from`. npos if none.
static size_t findOpen(const std::string& xml, const char* tag, size_t from) {
  size_t n = strlen(tag);
  for (size_t p = xml.find('<', from); p != std::string::npos; p = xml.find('<', p + 1)) {
    if (xml.compare(p + 1, n, tag) != 0) continue;
    char c = p + 1 + n < xml.size() ? xml[p + 1 + n] : '\0';
    if (c == '>' || c == '/' || isspace((unsigned char)c)) return p;
  }
  return std::string::npos;
}

std::string xmlText(const std::string& xml, const char* tag, size_t from, size_t* end) {
  size_t p = findOpen(xml, tag, from);
  if (p == std::string::npos) return "";
  size_t gt = xml.find('>', p);
  if (gt == std::string::npos) return "";
  if (xml[gt - 1] == '/') {  // <tag/>
    if (end) *end = gt + 1;
    return "";
  }
  std::string close = std::string("</") + tag + ">";
  size_t c = xml.find(close, gt);
  if (c == std::string::npos) return "";
  if (end) *end = c + close.size();
  return xmlUnescape(xml.substr(gt + 1, c - gt - 1));
}

std::string xmlAttr(const std::string& openTag, const char* attr) {
  std::string key = std::string(attr) + "=";
  for (size_t p = openTag.find(key); p != std::string::npos; p = openTag.find(key, p + 1)) {
    if (p > 0 && !isspace((unsigned char)openTag[p - 1])) continue;  // e.g. "protocolInfo" vs "Info"
    size_t q = p + key.size();
    if (q >= openTag.size()) return "";
    char quote = openTag[q];
    if (quote != '"' && quote != '\'') return "";
    size_t e = openTag.find(quote, q + 1);
    if (e == std::string::npos) return "";
    return xmlUnescape(openTag.substr(q + 1, e - q - 1));
  }
  return "";
}

std::string ssdpLocation(const std::string& r) {
  size_t i = 0;
  while (i < r.size()) {
    size_t e = r.find('\n', i);
    if (e == std::string::npos) e = r.size();
    std::string line = r.substr(i, e - i);
    if (line.size() > 9 && strncasecmp(line.c_str(), "location:", 9) == 0) {
      std::string v = line.substr(9);
      while (!v.empty() && isspace((unsigned char)v.front())) v.erase(0, 1);
      while (!v.empty() && isspace((unsigned char)v.back())) v.pop_back();
      return v;
    }
    i = e + 1;
  }
  return "";
}

static std::string header(const std::string& r, const char* name) {
  size_t n = strlen(name), i = 0;
  while (i < r.size()) {
    size_t e = r.find('\n', i);
    if (e == std::string::npos) e = r.size();
    std::string line = r.substr(i, e - i);
    if (line.size() > n && line[n] == ':' && strncasecmp(line.c_str(), name, n) == 0) {
      std::string v = line.substr(n + 1);
      while (!v.empty() && isspace((unsigned char)v.front())) v.erase(0, 1);
      while (!v.empty() && isspace((unsigned char)v.back())) v.pop_back();
      return v;
    }
    i = e + 1;
  }
  return "";
}

SsdpNotify parseSsdpNotify(const std::string& msg) {
  SsdpNotify out;
  if (msg.size() < 6 || strncasecmp(msg.c_str(), "NOTIFY", 6) != 0) return out;
  std::string nt = header(msg, "NT"), nts = header(msg, "NTS");
  if (nt.find("MediaServer") == std::string::npos && nt.find("ContentDirectory") == std::string::npos) return out;
  if (nts == "ssdp:alive") out.alive = true;
  else if (nts != "ssdp:byebye") return out;
  out.usn = header(msg, "USN");
  size_t cut = out.usn.find("::");  // one device sends several (device, services): key on the device
  if (cut != std::string::npos) out.usn.resize(cut);
  if (out.usn.empty()) return out;
  if (out.alive) {
    out.location = header(msg, "LOCATION");
    out.host = urlHost(out.location);
    if (out.host.empty()) return out;
  }
  out.ok = true;
  return out;
}

std::string ssdpSearch() {
  return "M-SEARCH * HTTP/1.1\r\n"
         "HOST: 239.255.255.250:1900\r\n"
         "MAN: \"ssdp:discover\"\r\n"
         "MX: 2\r\n"
         "ST: urn:schemas-upnp-org:device:MediaServer:1\r\n\r\n";
}

std::string urlOrigin(const std::string& url) {
  size_t s = url.find("://");
  if (s == std::string::npos) return "";
  size_t e = url.find('/', s + 3);
  return e == std::string::npos ? url : url.substr(0, e);
}

std::string resolveUrl(const std::string& base, const std::string& rel) {
  if (rel.find("://") != std::string::npos) return rel;
  std::string origin = urlOrigin(base);
  if (!rel.empty() && rel[0] == '/') return origin + rel;
  // relative to the base's directory
  size_t s = base.find("://");
  size_t slash = base.rfind('/');
  std::string dir = (slash != std::string::npos && s != std::string::npos && slash > s + 2) ? base.substr(0, slash + 1) : origin + "/";
  return dir + rel;
}

std::string urlHost(const std::string& url) {
  size_t s = url.find("://");
  if (s == std::string::npos) return "";
  std::string scheme = url.substr(0, s);
  for (auto& c : scheme) c = (char)tolower((unsigned char)c);
  if (scheme != "http" && scheme != "https") return "";
  size_t b = s + 3, e = url.find_first_of("/?#", b);
  std::string auth = url.substr(b, e == std::string::npos ? std::string::npos : e - b);
  size_t at = auth.rfind('@');
  if (at != std::string::npos) auth = auth.substr(at + 1);
  std::string host;
  if (!auth.empty() && auth[0] == '[') host = auth.substr(0, auth.find(']') + 1);
  else host = auth.substr(0, auth.find(':'));
  for (auto& c : host) c = (char)tolower((unsigned char)c);
  return host;
}

bool libraryUrlsSafe(const std::string& location, const std::string& controlUrl) {
  std::string a = urlHost(location), b = urlHost(controlUrl);
  if (a.empty() || a != b) return false;
  return !(a == "localhost" || a.rfind("127.", 0) == 0 || a == "0.0.0.0" || a == "[::1]" || a == "[::]");
}

bool parseMediaServer(const std::string& xml, const std::string& location, MediaServer& out) {
  std::string base = xmlText(xml, "URLBase");
  if (base.empty()) base = location;
  out.name = xmlText(xml, "friendlyName");
  size_t pos = 0, end = 0;
  while (true) {
    size_t p = findOpen(xml, "service", pos);
    if (p == std::string::npos) return false;
    std::string svc = xmlText(xml, "service", p, &end);
    if (end <= p) return false;
    pos = end;
    if (xmlText(svc, "serviceType").find("ContentDirectory") == std::string::npos) continue;
    std::string ctl = xmlText(svc, "controlURL");
    if (ctl.empty()) return false;
    out.controlUrl = resolveUrl(base, ctl);
    if (out.name.empty()) out.name = urlOrigin(location);
    return true;
  }
}

std::string browseRequest(const std::string& objectId, uint32_t start, uint32_t count) {
  return std::string(
             "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
             "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
             "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>"
             "<u:Browse xmlns:u=\"urn:schemas-upnp-org:service:ContentDirectory:1\">"
             "<ObjectID>") +
         xmlEscape(objectId) +
         "</ObjectID><BrowseFlag>BrowseDirectChildren</BrowseFlag><Filter>*</Filter>"
         "<StartingIndex>" + std::to_string(start) + "</StartingIndex>"
         "<RequestedCount>" + std::to_string(count) + "</RequestedCount>"
         "<SortCriteria></SortCriteria></u:Browse></s:Body></s:Envelope>";
}

uint32_t parseDuration(const std::string& s) {
  int h = 0, m = 0;
  double sec = 0;
  if (sscanf(s.c_str(), "%d:%d:%lf", &h, &m, &sec) != 3) return 0;
  if (h < 0 || h > 999 || m < 0 || m > 59 || !(sec >= 0 && sec < 61)) return 0;  // nonsense, or NaN
  return (uint32_t)((h * 3600 + m * 60) * 1000 + sec * 1000 + 0.5);
}

// A server's text is kept to a sane length: names and links longer than these are not real.
static const size_t MAX_TEXT = 256, MAX_URL = 1024, MAX_ENTRIES = 500;
static std::string clip(std::string s, size_t n) {
  if (s.size() > n) s.resize(n);
  return s;
}

static void fillEntry(const std::string& body, LibEntry& e) {
  e.title = clip(xmlText(body, "dc:title"), MAX_TEXT);
  e.artist = xmlText(body, "upnp:artist");
  if (e.artist.empty()) e.artist = xmlText(body, "dc:creator");
  if (e.artist.empty()) e.artist = xmlText(body, "upnp:albumArtist");
  e.artist = clip(e.artist, MAX_TEXT);
  e.album = clip(xmlText(body, "upnp:album"), MAX_TEXT);
  e.art = clip(xmlText(body, "upnp:albumArtURI"), MAX_URL);
}

std::vector<LibEntry> parseDidl(const std::string& d) {
  std::vector<LibEntry> out;
  size_t pos = 0;
  // The next of each kind, looked for again only once passed (a page of one kind would otherwise
  // search to the end for the other kind on every entry).
  size_t c = findOpen(d, "container", 0), it = findOpen(d, "item", 0);
  while (out.size() < MAX_ENTRIES) {
    if (c != std::string::npos && c < pos) c = findOpen(d, "container", pos);
    if (it != std::string::npos && it < pos) it = findOpen(d, "item", pos);
    size_t p = c < it ? c : it;
    if (p == std::string::npos) break;
    bool isC = p == c;
    const char* tag = isC ? "container" : "item";
    size_t gt = d.find('>', p);
    if (gt == std::string::npos) break;
    std::string open = d.substr(p, gt - p + 1);
    std::string close = std::string("</") + tag + ">";
    size_t e = d.find(close, gt);
    if (e == std::string::npos) break;
    std::string body = d.substr(gt + 1, e - gt - 1);
    pos = e + close.size();

    LibEntry en;
    en.container = isC;
    en.id = clip(xmlAttr(open, "id"), MAX_URL);
    std::string cc = xmlAttr(open, "childCount");
    if (!cc.empty()) en.children = (int32_t)std::min<unsigned long>(strtoul(cc.c_str(), nullptr, 10), 1000000UL);
    fillEntry(body, en);
    if (!isC) {
      // The first <res> with an audio protocol (or the first at all).
      size_t r = 0, rend = 0;
      std::string firstUrl, firstDur;
      while ((r = findOpen(body, "res", r)) != std::string::npos) {
        size_t rgt = body.find('>', r);
        if (rgt == std::string::npos) break;
        std::string ropen = body.substr(r, rgt - r + 1);
        rend = 0;
        std::string url = xmlText(body, "res", r, &rend);
        if (rend <= r) break;  // an unclosed <res> (a broken or hostile server): stop, don't loop forever
        std::string proto = xmlAttr(ropen, "protocolInfo");
        if (firstUrl.empty()) { firstUrl = url; firstDur = xmlAttr(ropen, "duration"); }
        if (proto.find("audio") != std::string::npos) { firstUrl = url; firstDur = xmlAttr(ropen, "duration"); break; }
        r = rend;
      }
      en.url = firstUrl.size() <= MAX_URL ? firstUrl : std::string();  // a cut link wouldn't play
      en.durMs = parseDuration(firstDur);
      std::string cls = xmlText(body, "upnp:class");
      if (!cls.empty() && cls.find("audioItem") == std::string::npos) continue;  // skip photos, videos
    }
    out.push_back(en);
  }
  return out;
}

BrowseResult parseBrowse(const std::string& soap) {
  BrowseResult r;
  if (soap.find("BrowseResponse") == std::string::npos) return r;
  std::string didl = xmlText(soap, "Result");  // unescaped once -> DIDL-Lite XML
  r.entries = parseDidl(didl);
  r.total = (uint32_t)strtoul(xmlText(soap, "TotalMatches").c_str(), nullptr, 10);
  r.ok = true;
  return r;
}

// One playlist line: no line breaks, so a title can't add entries of its own.
static std::string oneLine(const std::string& s) {
  std::string o;
  for (char c : s) o += (c == '\n' || c == '\r') ? ' ' : c;
  return o;
}

std::string makeM3u(const std::vector<LibEntry>& entries, size_t from) {
  std::string m = "#EXTM3U\n";
  for (size_t i = from; i < entries.size(); i++) {
    const LibEntry& e = entries[i];
    if (e.container || e.url.empty()) continue;
    if (e.url.find_first_of("\r\n") != std::string::npos) continue;
    if (!e.art.empty()) m += "#EXTURL:" + oneLine(e.art) + "\n";
    m += "#EXTINF:" + std::to_string(e.durMs / 1000) + "," + oneLine(e.artist.empty() ? "" : e.artist + " - ") + oneLine(e.title) + "\n";
    m += e.url + "\n";
  }
  return m;
}

}  // namespace shantyman
