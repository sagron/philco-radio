#pragma once
// Pure helpers for the home hub (accounts, profiles, sessions), tested on the host.
#include <stdint.h>

#include <string>
#include <vector>

namespace shantyman {

// Value of cookie `name` in a Cookie header ("a=1; psess=abc; b=2"), "" if absent.
std::string cookieValue(const std::string& header, const char* name);

// Account and profile names people type: 1–32 characters, no control characters or quotes.
bool validName(const std::string& s);
// Passwords: at least 6 characters.
bool validPassword(const std::string& s);

// Several profiles active on one screen: their favorite frequencies on a band, merged in the
// order the profiles were picked, without duplicates.
std::vector<uint32_t> mergeFavorites(const std::vector<std::vector<uint32_t>>& lists);
// Add or remove khz in list (favorites are capped at `cap`); returns true if it's now in the list.
bool toggleFavorite(std::vector<uint32_t>& list, uint32_t khz, size_t cap = 12);

// "a, b" style lowercase hex of bytes.
std::string toHex(const uint8_t* p, size_t n);
// Constant-time comparison of two equal-length strings (false if lengths differ).
bool sameSecret(const std::string& a, const std::string& b);

// Strip a query string: "/api/lib?x=1" → "/api/lib".
std::string pathOnly(const std::string& uri);
// Value of a query parameter (undecoded except %XX and +), "" if absent.
std::string queryParam(const std::string& uri, const char* key);
// Is the parameter there at all ("?demo", "?demo=1", "?x=1&demo")?
bool queryHasKey(const std::string& uri, const char* key);

// A request path that means exactly what it says: starts with '/', and has no '%' escapes,
// "//", "/." segments, backslashes or control characters. Paths that fail are refused before
// any role or file check, so "/api/%62ackup" or "//tls/key.pem" can't slip past one.
bool plainPath(const std::string& path);
// The web files anyone may fetch without signing in (the HTTPS front end serves only these):
// the app's pages, scripts and icons, the static and announcement clips. Never the radio's own
// data (stations, accounts, sessions, certificates, settings).
bool publicAssetPath(const std::string& path);
// Profile ids the radio makes: "p" and 8 lowercase hex digits.
bool validProfileId(const std::string& id);
bool validPin(const std::string& pin);  // 4–8 digits
// "#rrggbb"
bool validHexColor(const std::string& c);
// Cross-site check for state-changing requests and WebSocket handshakes: an Origin header,
// when there is one, must be this host over https ("https://" + Host).
bool sameOrigin(const std::string& origin, const std::string& host);
// True when the browser says an /api request came from another site, or is a page navigation
// (a link or a redirect, which the SameSite=Lax cookie still rides along on). The app only
// fetches its API from its own pages. Empty headers (older browsers, scripts) pass.
bool crossSiteApiRequest(const std::string& fetchSite, const std::string& fetchMode);

}  // namespace shantyman

namespace shantyman {

// After a firmware update the new version is "on trial" until it has run well for a minute.
// Each start while on trial counts; after this many it goes back to the previous version.
constexpr int ROLLBACK_AFTER_STARTS = 3;
inline bool shouldRollBack(bool onTrial, int starts) { return onTrial && starts > ROLLBACK_AFTER_STARTS; }

// "Chrome on Android", "Safari on iPhone", "Firefox on Windows"… for the signed-in devices list.
std::string deviceName(const std::string& userAgent);

}  // namespace shantyman
