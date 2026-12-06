#pragma once
// Checks behind downloads (src/downloads.cpp): extra voices and sound packs fetched from a library
// on the web. Everything a catalog says is checked before it becomes a request or a file name, so a
// bad or hostile catalog can't reach other servers, other ports or other folders. Pure C++,
// unit-tested on a PC.
#include <stdint.h>

#include <string>

namespace shantyman {

// A library address: https only, on the standard port (443), a host name, and a path ending in "/"
// (added if missing). Returns "" if it isn't acceptable.
std::string normalizeLibraryUrl(const std::string& url);

// A pack's id: 1-32 of a-z, 0-9, "_" and "-", starting with a letter or digit.
bool packIdOk(const std::string& id);

// A file's path in a catalog, relative to the library: one or more segments separated by "/", each
// 1-64 of A-Z, a-z, 0-9, ".", "_" and "-", none starting with "." (so no "..", no hidden files), at
// most 160 characters, no leading "/". The last segment must have an allowed extension (.mp3, .wav,
// .ogg, .json, .txt).
bool packPathOk(const std::string& path);

// The last segment of a path ("voices/af_sky/am.mp3" -> "am.mp3").
std::string pathBaseName(const std::string& path);

// 64 hexadecimal digits (a SHA-256 written out).
bool sha256HexOk(const std::string& hex);

// Where pack kinds go on the card or in the radio's extras space: "voice" -> "/voices". "" for a
// kind this firmware doesn't know (it's listed, but can't be installed until an update).
const char* packFolder(const std::string& kind);

}  // namespace shantyman
