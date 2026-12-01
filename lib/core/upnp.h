#pragma once
// Just enough UPnP/DLNA to browse a media server (Plex, Jellyfin, Emby, MiniDLNA, most NAS boxes)
// and hand the WiiM a playlist. Pure string work, so it is tested on the host.
//
//  1. SSDP M-SEARCH for MediaServer devices -> LOCATION header (device description URL)
//  2. Device description -> friendly name + ContentDirectory control URL
//  3. ContentDirectory Browse (SOAP) -> DIDL-Lite: containers (folders, albums) and items (tracks)
//  4. An .m3u of the chosen tracks for setPlayerCmd:m3u:play
#include <stdint.h>

#include <string>
#include <vector>

namespace shantyman {

std::string xmlUnescape(const std::string& s);
std::string xmlEscape(const std::string& s);

// Text of the first <tag ...>text</tag> at or after `from` (tag may include a namespace prefix,
// e.g. "dc:title"). `end` (optional) receives the position after the closing tag. "" if missing.
std::string xmlText(const std::string& xml, const char* tag, size_t from = 0, size_t* end = nullptr);
// Value of attr="..." inside an opening tag string such as <res duration="0:03:12.000" ...>.
std::string xmlAttr(const std::string& openTag, const char* attr);

// LOCATION: header from an SSDP response (case-insensitive). "" if none.
std::string ssdpLocation(const std::string& response);
// The M-SEARCH request for media servers.
std::string ssdpSearch();

// A device announcing itself ("NOTIFY * HTTP/1.1"): ssdp:alive when it appears (and every so often
// after), ssdp:byebye when it goes. Only media-server announcements count (MediaServer device or
// ContentDirectory service); anything else, or anything that isn't a NOTIFY, gives ok = false.
struct SsdpNotify {
  bool ok = false;
  bool alive = false;    // false: byebye
  std::string usn;       // the announcer's unique name (the same in alive and byebye)
  std::string location;  // device description URL (alive only)
  std::string host;      // host part of the location ("" for byebye)
};
SsdpNotify parseSsdpNotify(const std::string& msg);

struct MediaServer {
  std::string name;        // friendlyName
  std::string controlUrl;  // absolute ContentDirectory control URL
};
// Parse a device description fetched from `location`. False if it has no ContentDirectory.
bool parseMediaServer(const std::string& xml, const std::string& location, MediaServer& out);
// "http://host:port" part of a URL, and a relative path resolved against it.
std::string urlOrigin(const std::string& url);
std::string resolveUrl(const std::string& base, const std::string& rel);
// Lower-case host of an http(s) URL, without port or user info ("" if it isn't one).
std::string urlHost(const std::string& url);
// A media server may only point the radio back at itself: the browse URL must be on the same host
// as its description, over http(s), and never the radio's own loopback address (another device
// answering discovery could otherwise make the radio send requests anywhere).
bool libraryUrlsSafe(const std::string& location, const std::string& controlUrl);

// SOAP body and SOAPACTION header value for Browse(BrowseDirectChildren).
std::string browseRequest(const std::string& objectId, uint32_t start, uint32_t count);
constexpr const char* BROWSE_ACTION = "\"urn:schemas-upnp-org:service:ContentDirectory:1#Browse\"";

struct LibEntry {
  bool container = false;
  std::string id, title, artist, album, art, url;
  uint32_t durMs = 0;
  int32_t children = -1;  // containers: childCount if the server gives it
};
struct BrowseResult {
  std::vector<LibEntry> entries;
  uint32_t total = 0;  // TotalMatches
  bool ok = false;
};
// Parse a Browse SOAP response (the DIDL-Lite inside <Result> is XML-escaped).
BrowseResult parseBrowse(const std::string& soap);
// DIDL-Lite itself (already unescaped).
std::vector<LibEntry> parseDidl(const std::string& didl);
// "H:MM:SS(.mmm)" -> ms.
uint32_t parseDuration(const std::string& s);

// Extended M3U of the playable entries, starting at index `from` (skipping containers).
std::string makeM3u(const std::vector<LibEntry>& entries, size_t from);

}  // namespace shantyman
