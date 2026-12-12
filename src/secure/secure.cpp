#include "overrides.h"
#include "secure.h"


#include <ArduinoJson.h>
#include <Update.h>
#include <ESPmDNS.h>
#include <HTTPClient.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_http_server.h>
#include <esp_rom_crc.h>
#include <mdns.h>
#include <lwip/sockets.h>
#include <mbedtls/sha256.h>

#include <memory>
#include <mutex>

#include <map>
#include <string>
#include <vector>

#include "accounts.h"
#include "acme.h"
#include "tls_server.h"
#include "app_state.h"
#include "guest_links.h"
#include "bands.h"
#include "dial.h"
#include "fw_update.h"
#include "checksum.h"
#include "light_scenes.h"
#include "moods.h"
#include "cloud.h"
#include "hub_logic.h"
#include "link_proto.h"
#include "logbuf.h"
#include "rollback.h"
#include "netconfig.h"
#include "settings.h"
#include "tls.h"
#include "web.h"
#include "../netlink.h"
#include "../mem.h"

namespace secure {

using shantyman::Role;

// The server's handle. The main loop reads it to send updates while restartWork stops the server
// and starts a new one: whoever uses it holds srvMu from reading it until the send is queued, and
// the restart takes it away under srvMu before stopping the old server (outside the lock, since a
// handler still running in that server may need the lock to finish).
static httpd_handle_t srv = nullptr;
static std::mutex srvMu;
static SemaphoreHandle_t cmu;  // clients
struct Client {
  std::string token;          // raw session token (kept in RAM only)
  bool musicPending = false;  // a visualizer update queued for it and not sent yet
};
static std::map<int, Client> clients;
static volatile bool restartWanted = false;

bool running() {
  std::lock_guard<std::mutex> l(srvMu);
  return srv != nullptr;
}
size_t clientCount() {
  std::lock_guard<std::mutex> l(srvMu);
  if (!srv) return 0;
  xSemaphoreTake(cmu, portMAX_DELAY);
  size_t n = clients.size();
  xSemaphoreGive(cmu);
  return n;
}

// ------------------------------------------------------------------ helpers

static const char* statusText(int code) {
  switch (code) {
    case 200: return "200 OK";
    case 201: return "201 Created";
    case 202: return "202 Accepted";
    case 204: return "204 No Content";
    case 302: return "302 Found";
    case 400: return "400 Bad Request";
    case 401: return "401 Unauthorized";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 409: return "409 Conflict";
    case 413: return "413 Payload Too Large";
    case 429: return "429 Too Many Requests";
    case 502: return "502 Bad Gateway";
    case 503: return "503 Service Unavailable";
    case 504: return "504 Gateway Timeout";
    default: return code < 400 ? "200 OK" : "500 Internal Server Error";
  }
}

static esp_err_t send(httpd_req_t* r, int code, const char* type, const String& body) {
  httpd_resp_set_status(r, statusText(code));
  httpd_resp_set_type(r, type);
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  return httpd_resp_send(r, body.c_str(), body.length());
}
static esp_err_t sendJson(httpd_req_t* r, int code, const String& json) { return send(r, code, "application/json", json); }
static esp_err_t sendErr(httpd_req_t* r, int code, const String& msg) {
  JsonDocument d;
  d["error"] = msg;
  String out;
  serializeJson(d, out);
  return sendJson(r, code, out);
}

static std::string header(httpd_req_t* r, const char* name) {
  size_t n = httpd_req_get_hdr_value_len(r, name);
  if (!n) return "";
  std::string v(n + 1, '\0');
  httpd_req_get_hdr_value_str(r, name, &v[0], n + 1);
  v.resize(n);
  return v;
}

// A client that stops sending mid-body is dropped after this many receive timeouts (about
// 5 s each), so one stalled connection can't hold the server's only task forever.
static constexpr int MAX_STALLS = 6;

// Reads the request's body into out. 0, or the status to answer with (bodyError says why): 413 too
// big, 503 no memory for it just now, 400 it didn't all arrive.
static int readBody(httpd_req_t* r, String& out, size_t max = 131072) {
  if (r->content_len > max) return 413;
  out = "";
  Scratch buf(1024);
  if (!buf.ok() || !out.reserve(r->content_len)) return 503;
  size_t left = r->content_len;
  int stalls = 0;
  while (left) {
    int n = httpd_req_recv(r, buf.chars(), left < buf.size() ? left : buf.size());
    if (n == HTTPD_SOCK_ERR_TIMEOUT) {
      if (++stalls > MAX_STALLS) return 400;
      continue;
    }
    if (n <= 0) return 400;
    stalls = 0;
    if (!out.concat(buf.chars(), n)) return 503;
    left -= n;
  }
  return 0;
}

static const char* bodyError(int status) {
  return status == 413   ? "Too big."
         : status == 503 ? "The radio is short of memory just now: try again in a minute."
                         : "Bad request.";
}

static std::string clientIp(httpd_req_t* r) {
  int fd = httpd_req_to_sockfd(r);
  struct sockaddr_in6 a;
  socklen_t len = sizeof a;
  if (getpeername(fd, (struct sockaddr*)&a, &len) != 0) return "?";
  char buf[48] = "?";
  const char* ok = a.sin6_family == AF_INET ? inet_ntop(AF_INET, &((struct sockaddr_in*)&a)->sin_addr, buf, sizeof buf)
                                            : inet_ntop(AF_INET6, &a.sin6_addr, buf, sizeof buf);
  return ok ? buf : "?";
}

static std::string tokenOf(httpd_req_t* r) { return shantyman::cookieValue(header(r, "Cookie"), "__Host-psess"); }

static bool sessionOf(httpd_req_t* r, accounts::Session& s, std::string* tok = nullptr) {
  std::string t = tokenOf(r);
  if (t.empty() || !accounts::session(t, s)) return false;
  if (s.account.empty() && !state.guestOn) return false;  // guest access turned off
  if (tok) *tok = t;
  return true;
}

static esp_err_t setCookieAndJson(httpd_req_t* r, const std::string& tok, uint32_t hours, const String& json) {
  std::string c = "__Host-psess=" + tok + "; Path=/; Max-Age=" + std::to_string(hours * 3600) + "; HttpOnly; Secure; SameSite=Lax";
  httpd_resp_set_hdr(r, "Set-Cookie", c.c_str());
  return sendJson(r, 200, json);  // c stays alive until the response is sent
}

// A few wrong passwords from one address → wait a bit. (Times compared as differences, so
// they survive millis() wrapping after 49 days.)
static std::map<std::string, std::pair<int, uint32_t>> fails;
static bool throttled(const std::string& ip) {
  auto it = fails.find(ip);
  return it != fails.end() && it->second.first >= 5 && (int32_t)(it->second.second - millis()) > 0;
}
static void noteFail(const std::string& ip) {
  auto& f = fails[ip];
  if ((int32_t)(f.second - millis()) <= 0) f.first = 0;
  f.first++;
  f.second = millis() + 30000;
  if (fails.size() > 64) fails.erase(fails.begin());
}

// Risky admin actions (shantyman::requestNeedsConfirm / commandNeedsConfirm) need the admin's
// password again, even when signed in; it holds for 10 minutes on that screen (its session), in
// RAM only, so a restart asks again. A screen left signed in can't wipe the Wi-Fi or let people in.
static constexpr uint32_t CONFIRM_MS = 10 * 60 * 1000;
static std::map<std::string, uint32_t> confirmedUntil;
static bool confirmed(const std::string& tok) {
  auto it = confirmedUntil.find(tok);
  return !tok.empty() && it != confirmedUntil.end() && (int32_t)(it->second - millis()) > 0;
}
static esp_err_t askConfirm(httpd_req_t* r) {
  return sendJson(r, 403, "{\"error\":\"Confirm your password to do that.\",\"confirm\":true}");
}

static String meJson(const accounts::Session& s) {
  JsonDocument d;
  d["signedIn"] = true;
  d["guest"] = s.account.empty();
  JsonDocument p;
  deserializeJson(p, accounts::personalJson(s));
  for (JsonPair kv : p.as<JsonObject>()) d[kv.key()] = kv.value();
  d["host"] = netcfg::liveHostName() + ".local";
  String out;
  serializeJson(d, out);
  return out;
}

// The body as JSON. status: 0, or what to answer with (bodyError says why).
static JsonDocument bodyJson(httpd_req_t* r, int& status) {
  JsonDocument d;
  String b;
  status = readBody(r, b, 16384);
  if (!status) {
    DeserializationError e = deserializeJson(d, b);
    status = !e ? 0 : e == DeserializationError::NoMemory ? 503 : 400;
  }
  return d;
}

// ------------------------------------------------------------------ sign-in

static bool requireAccount(httpd_req_t* r, accounts::Session& s, std::string* tok);
static bool requireAdmin(httpd_req_t* r, accounts::Session& s);

// Recovery window (the board's BOOT button held): the sign-in page can set an admin password.
static uint32_t recoverUntil = 0;
static bool recovering() { return recoverUntil && (int32_t)(recoverUntil - millis()) > 0; }
void startRecovery() {
  recoverUntil = millis() + 15UL * 60 * 1000;
  if (!recoverUntil) recoverUntil = 1;
  log_w("secure: recovery — the sign-in page offers a new admin password for 15 minutes");
}

static std::string agentOf(httpd_req_t* r) { return header(r, "User-Agent"); }

static esp_err_t hMe(httpd_req_t* r) {
  accounts::Session s;
  if (sessionOf(r, s)) return sendJson(r, 200, meJson(s));
  JsonDocument d;
  d["signedIn"] = false;
  d["login"] = true;
  d["setup"] = accounts::needsSetup();
  d["recover"] = recovering();
  String out;
  serializeJson(d, out);
  return sendJson(r, 200, out);  // not signed in is an answer, not an error (no red line in the browser)
}

static esp_err_t hToken(httpd_req_t* r) {  // older pages ask for a WebSocket token first
  accounts::Session s;
  if (sessionOf(r, s)) return sendJson(r, 200, "{\"token\":\"tls\"}");
  return sendJson(r, 401, "{\"login\":true}");
}

static esp_err_t hLogin(httpd_req_t* r) {
  std::string ip = clientIp(r);
  if (throttled(ip)) return sendErr(r, 429, "Too many tries — wait 30 seconds.");
  int bad;
  JsonDocument d = bodyJson(r, bad);
  if (bad) return sendErr(r, bad, bodyError(bad));
  std::string name = (const char*)(d["name"] | ""), pw = (const char*)(d["password"] | "");
  if (!accounts::checkPassword(name, pw)) {
    noteFail(ip);
    return sendErr(r, 401, "That name and password don't match.");
  }
  fails.erase(ip);
  std::string tok = accounts::startSession(name, accounts::roleOf(name), 60 * 24, agentOf(r));
  accounts::Session s;
  accounts::session(tok, s);
  return setCookieAndJson(r, tok, 60 * 24, meJson(s));
}

static esp_err_t hSetup(httpd_req_t* r) {  // the very first account (becomes the admin)
  if (!accounts::needsSetup()) return sendErr(r, 409, "Accounts are already set up — sign in.");
  int bad;
  JsonDocument d = bodyJson(r, bad);
  if (bad) return sendErr(r, bad, bodyError(bad));
  std::string name = (const char*)(d["name"] | ""), pw = (const char*)(d["password"] | ""), err;
  if (!accounts::create(name, pw, Role::Admin, err)) return sendErr(r, 400, err.c_str());
  std::string tok = accounts::startSession(name, Role::Admin, 60 * 24, agentOf(r));
  accounts::Session s;
  accounts::session(tok, s);
  return setCookieAndJson(r, tok, 60 * 24, meJson(s));
}

static esp_err_t hRecover(httpd_req_t* r) {
  if (!recovering()) return sendErr(r, 403, "Recovery isn't on. Hold the BOOT button on the radio's board for 10 seconds first.");
  int bad;
  JsonDocument d = bodyJson(r, bad);
  if (bad) return sendErr(r, bad, bodyError(bad));
  std::string name = (const char*)(d["name"] | ""), pw = (const char*)(d["password"] | ""), err;
  if (!accounts::recoverAdmin(name, pw, err)) return sendErr(r, 400, err.c_str());
  recoverUntil = 0;
  log_w("secure: admin password set by recovery for %s", name.c_str());
  std::string tok = accounts::startSession(name, Role::Admin, 60 * 24, agentOf(r));
  accounts::Session s;
  accounts::session(tok, s);
  return setCookieAndJson(r, tok, 60 * 24, meJson(s));
}

// Signed-in devices: yours (an admin sees everyone's), and signing one out.
static esp_err_t hSessions(httpd_req_t* r) {
  accounts::Session s;
  std::string tok;
  if (!requireAccount(r, s, &tok)) return ESP_OK;
  bool admin = s.role == Role::Admin;
  if (r->method == HTTP_GET) {
    JsonDocument d;
    JsonArray a = d["sessions"].to<JsonArray>();
    accounts::sessionsJson(s.account, admin, tok, a);
    for (JsonObject o : a) o["device"] = shantyman::deviceName((const char*)(o["agent"] | ""));
    String out;
    serializeJson(d, out);
    return sendJson(r, 200, out);
  }
  int bad;
  JsonDocument d = bodyJson(r, bad);
  if (bad) return sendErr(r, bad, bodyError(bad));
  std::string err;
  if (d["action"] == "revoke") {
    if (!accounts::endSessionById((const char*)(d["id"] | ""), s.account, admin, err)) return sendErr(r, 400, err.c_str());
    return sendJson(r, 200, "{\"ok\":true}");
  }
  if (d["action"] == "revokeOthers") {  // sign out everywhere else
    JsonDocument l;
    JsonArray a = l.to<JsonArray>();
    accounts::sessionsJson(s.account, false, tok, a);
    for (JsonObject o : a)
      if (!(o["current"] | false)) accounts::endSessionById((const char*)(o["id"] | ""), s.account, false, err);
    return sendJson(r, 200, "{\"ok\":true}");
  }
  return sendErr(r, 400, "Unknown action.");
}

// Diagnostics for admins: uptime, memory, Wi-Fi, why it last restarted, and recent log lines.
// POST {level, sd, sdMB} changes the log settings.
static esp_err_t hDiag(httpd_req_t* r) {
  accounts::Session s;
  if (!requireAdmin(r, s)) return ESP_OK;
  if (r->method == HTTP_POST) {
    String body, err;
    int st = readBody(r, body, 1024);
    if (st) return sendErr(r, st, bodyError(st));
    JsonDocument in;
    if (deserializeJson(in, body)) return sendErr(r, 400, "Bad request.");
    if (!logbuf::configure(in.as<JsonVariantConst>(), err)) return sendErr(r, 400, err.c_str());
  }
  JsonDocument d;
  logbuf::diagJson(d.to<JsonObject>());
  logbuf::linesJson(d["log"].to<JsonArray>());
  String out;
  serializeJson(d, out);
  return sendJson(r, 200, out);
}

// The log kept on the SD card, oldest first, as one text file to save; then the lines in memory
// that haven't reached the card yet are left out (they're on the Diagnostics page).
static esp_err_t hDiagLog(httpd_req_t* r) {
  accounts::Session s;
  if (!requireAdmin(r, s)) return ESP_OK;
  Scratch buf(4096);
  if (!buf.ok()) return sendErr(r, 503, "The radio is short of memory just now: try again in a minute.");
  httpd_resp_set_type(r, "text/plain; charset=utf-8");
  httpd_resp_set_hdr(r, "Content-Disposition", "attachment; filename=\"shantyman-log.txt\"");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  bool any = false, ok = true;
  logbuf::eachSavedFile([&](File& f) {
    any = true;
    while (ok) {
      size_t n = f.read(buf.data(), buf.size());
      if (!n) break;
      ok = httpd_resp_send_chunk(r, buf.chars(), n) == ESP_OK;
    }
    return ok;
  });
  if (!ok) return ESP_FAIL;
  if (!any) {  // no card copy: the lines in memory instead
    JsonDocument d;
    JsonArray a = d.to<JsonArray>();
    logbuf::linesJson(a);
    for (JsonVariant v : a) {
      String line = v.as<String>() + "\n";
      if (httpd_resp_send_chunk(r, line.c_str(), line.length()) != ESP_OK) return ESP_FAIL;
    }
  }
  return httpd_resp_send_chunk(r, nullptr, 0);
}

static esp_err_t hLogout(httpd_req_t* r) {
  std::string t = tokenOf(r);
  if (!t.empty()) accounts::endSession(t);
  httpd_resp_set_hdr(r, "Set-Cookie", "__Host-psess=; Path=/; Max-Age=0; HttpOnly; Secure; SameSite=Lax");
  return sendJson(r, 200, "{\"ok\":true}");
}

// Guests: the QR code's link carries a passcode — a guest QR code (good for state.guestHours from
// when it was shown) or a saved guest link (guestlinks).
static esp_err_t guestSession(httpd_req_t* r, bool redirect) {
  std::string uri = r->uri, k = shantyman::queryParam(uri, "k");
  if (!state.guestOn) return sendErr(r, 403, "Guest access is off.");
  String link = k.empty() ? String() : guestlinks::match(k.c_str());
  if (link.isEmpty() && !state.guestOpen) return sendErr(r, 403, "This guest code has run out. Ask for a new one.");
  // Already signed in to an account on this browser (someone in the house scanned a guest QR, or
  // another site sent the browser here): keep that sign-in rather than swap it for a guest one.
  {
    accounts::Session cur;
    std::string have = tokenOf(r);
    if (!have.empty() && accounts::session(have, cur) && !cur.account.empty()) {
      if (redirect) {
        httpd_resp_set_status(r, "302 Found");
        httpd_resp_set_hdr(r, "Location", "/display.html");
        return httpd_resp_send(r, nullptr, 0);
      }
      return sendJson(r, 200, "{\"token\":\"tls\"}");
    }
  }
  std::string tok;
  uint32_t maxAge;
  if (link.startsWith("c:") && !state.guestHours) {
    // Permanent QR codes (an admin's choice): like a saved link, 90 days at a time.
    tok = accounts::startSession("", Role::Guest, 90 * 24, agentOf(r), link.c_str(), 0);
    maxAge = 90 * 86400;
  } else if (link.startsWith("c:")) {
    // QR code: signed in until it runs out (the radio signs them out then, too).
    uint32_t exp = guestlinks::expiresOf(link), t = (uint32_t)time(nullptr);
    uint32_t left = (exp && t > 1700000000 && exp > t) ? exp - t : (uint32_t)state.guestHours * 3600;
    tok = accounts::startSession("", Role::Guest, (left + 3599) / 3600, agentOf(r), link.c_str(), exp);
    maxAge = left;
  } else if (!link.isEmpty()) {
    // Saved link: signed in until it expires or is removed, 90 days at a time.
    tok = accounts::startSession("", Role::Guest, 90 * 24, agentOf(r), link.c_str(), guestlinks::expiresOf(link));
    maxAge = 90 * 86400;
  } else {
    // Anyone on the Wi-Fi (no code): a day at a time.
    tok = accounts::startSession("", Role::Guest, 24);
    maxAge = 86400;
  }
  std::string c = "__Host-psess=" + tok + "; Path=/; Max-Age=" + std::to_string(maxAge) + "; HttpOnly; Secure; SameSite=Lax";
  httpd_resp_set_hdr(r, "Set-Cookie", c.c_str());
  if (redirect) {
    httpd_resp_set_status(r, "302 Found");
    httpd_resp_set_hdr(r, "Location", "/display.html?guest=1");
    return httpd_resp_send(r, nullptr, 0);
  }
  return sendJson(r, 200, "{\"token\":\"tls\"}");
}
static esp_err_t hGuestPage(httpd_req_t* r) { return guestSession(r, true); }

// A fresh guest QR code each time a screen shows one (any account; guests can't make more), the
// live codes for the guest list (admins), and cancelling one (admins: its guests are signed out).
static esp_err_t hGuestCode(httpd_req_t* r) {
  accounts::Session s;
  if (!requireAccount(r, s, nullptr)) return ESP_OK;
  if (shantyman::crossSiteApiRequest(header(r, "Sec-Fetch-Site"), header(r, "Sec-Fetch-Mode")))
    return sendErr(r, 403, "Not from this radio's page.");
  bool admin = s.role == Role::Admin;
  JsonDocument out;
  if (r->method == HTTP_POST) {
    String body;
    if (int bad = r->content_len ? readBody(r, body, 512) : 0) return sendErr(r, bad, bodyError(bad));
    JsonDocument d;
    deserializeJson(d, body);
    if (d["cancel"].is<const char*>()) {
      if (!admin) return sendErr(r, 403, "Only an admin can cancel a guest code.");
      String id = (const char*)d["cancel"];
      if (!id.startsWith("c:") || !guestlinks::remove(id)) return sendErr(r, 404, "That code has already run out.");
      endLinkSessions(id);
    } else {
      if (!state.guestOn) return sendErr(r, 403, "Guest access is off.");
      guestlinks::Issued c = guestlinks::issueCode(s.account.c_str());
      for (auto& id : c.dropped) endLinkSessions(id);  // pushed out by the 50-code cap: its guests go too
      out["key"] = c.key;
      out["expires"] = c.expires;  // 0: the radio doesn't know the time yet
      out["hours"] = state.guestHours;
      if (!admin) {
        String o;
        serializeJson(out, o);
        return sendJson(r, 200, o);
      }
    }
  } else if (!admin) {
    return sendErr(r, 403, "Only an admin can see the guest codes.");
  }
  guestlinks::codesJson(out["codes"].to<JsonArray>());
  String o;
  serializeJson(out, o);
  return sendJson(r, 200, o);
}
static esp_err_t hGuestApi(httpd_req_t* r) { return guestSession(r, false); }

// ------------------------------------------------------------------ accounts and profiles

static bool requireAccount(httpd_req_t* r, accounts::Session& s, std::string* tok = nullptr) {
  if (!sessionOf(r, s, tok)) return sendErr(r, 401, "Sign in first."), false;
  if (s.account.empty()) return sendErr(r, 403, "Guests can't do that."), false;
  // A limited profile picks profiles (a PIN keeps others locked) and keeps its own display settings;
  // nothing else on the account (passwords, guest codes, voice links, devices) is its to change.
  if (s.role == Role::Limited && strcmp(r->uri, "/api/profiles") && strncmp(r->uri, "/api/me/prefs", 13))
    return sendErr(r, 403, "A limited profile can't do that."), false;
  return true;
}
static bool requireAdmin(httpd_req_t* r, accounts::Session& s) {
  if (!requireAccount(r, s)) return false;
  if (s.role != Role::Admin) return sendErr(r, 403, "Only an admin can do that."), false;
  return true;
}

static esp_err_t hAccounts(httpd_req_t* r) {
  accounts::Session s;
  if (!requireAccount(r, s)) return ESP_OK;
  std::string err;
  if (r->method == HTTP_GET) {
    if (s.role != Role::Admin) return sendErr(r, 403, "Only an admin can see accounts.");
    JsonDocument d;
    accounts::listJson(d.to<JsonArray>());
    String out;
    serializeJson(d, out);
    return sendJson(r, 200, out);
  }
  int bad;
  JsonDocument d = bodyJson(r, bad);
  if (bad) return sendErr(r, bad, bodyError(bad));
  std::string action = (const char*)(d["action"] | ""), name = (const char*)(d["name"] | "");
  if (action == "password") {  // your own (with the current one), or anyone's if you're an admin
    if (name.empty()) name = s.account;
    if (name != s.account && s.role != Role::Admin) return sendErr(r, 403, "Only an admin can change someone else's password.");
    if (name != s.account && !confirmed(tokenOf(r))) return askConfirm(r);
    if (name == s.account) {
      std::string ip = clientIp(r);
      if (throttled(ip)) return sendErr(r, 429, "Too many tries — wait 30 seconds.");
      if (!accounts::checkPassword(name, (const char*)(d["old"] | ""))) {
        noteFail(ip);
        return sendErr(r, 401, "Your current password isn't right.");
      }
    }
    if (!accounts::setPassword(name, (const char*)(d["password"] | ""), err)) return sendErr(r, 400, err.c_str());
    // Screens signed in with the old password sign in again (yours: all but this one).
    if (name != s.account) accounts::endSessionsOf(name);
    else accounts::endSessionsOfExcept(name, tokenOf(r));
    return sendJson(r, 200, "{\"ok\":true}");
  }
  if (s.role != Role::Admin) return sendErr(r, 403, "Only an admin can manage accounts.");
  if (!confirmed(tokenOf(r))) return askConfirm(r);
  Role role = Role::Member;
  shantyman::roleFromName(d["role"] | "member", role);
  bool ok = false;
  if (action == "create") ok = accounts::create(name, (const char*)(d["password"] | ""), role, err);
  else if (action == "role") ok = accounts::setRole(name, role, err);
  else if (action == "remove") ok = name != s.account ? accounts::remove(name, err) : (err = "You can't remove yourself.", false);
  else return sendErr(r, 400, "Unknown action.");
  return ok ? sendJson(r, 200, "{\"ok\":true}") : sendErr(r, 400, err.c_str());
}

// {password}: the signed-in admin confirms it is still them (see confirmed()).
static esp_err_t hConfirm(httpd_req_t* r) {
  accounts::Session s;
  std::string tok;
  if (!requireAccount(r, s, &tok)) return ESP_OK;
  if (s.role != Role::Admin) return sendErr(r, 403, "Only an admin can do that.");
  std::string ip = clientIp(r);
  if (throttled(ip)) return sendErr(r, 429, "Too many tries — wait 30 seconds.");
  int bad;
  JsonDocument d = bodyJson(r, bad);
  if (bad == 503) return sendErr(r, bad, bodyError(bad));  // not a wrong password: no strike for it
  if (bad || !accounts::checkPassword(s.account, (const char*)(d["password"] | ""))) {
    noteFail(ip);
    return sendErr(r, 401, "That isn't your password.");
  }
  for (auto it = confirmedUntil.begin(); it != confirmedUntil.end();)  // drop the expired ones
    it = (int32_t)(it->second - millis()) <= 0 ? confirmedUntil.erase(it) : std::next(it);
  confirmedUntil[tok] = millis() + CONFIRM_MS;
  return sendJson(r, 200, "{\"ok\":true,\"seconds\":600}");
}

static esp_err_t hProfiles(httpd_req_t* r) {
  accounts::Session s;
  std::string tok;
  if (!requireAccount(r, s, &tok)) return ESP_OK;
  if (r->method == HTTP_GET) return sendJson(r, 200, accounts::personalJson(s));
  int bad;
  JsonDocument d = bodyJson(r, bad);
  if (bad) return sendErr(r, bad, bodyError(bad));
  std::string action = (const char*)(d["action"] | ""), err, id = (const char*)(d["id"] | "");
  if (s.role == Role::Limited && action != "active") return sendErr(r, 403, "A limited profile can't do that.");
  bool ok = false;
  if (action == "type") {  // {id, type: admin|member|limited, maxVol}: up to the account's own role
    Role t = Role::Guest;
    if (!shantyman::roleFromName(d["type"] | "", t)) return sendErr(r, 400, "Unknown profile type.");
    ok = accounts::setProfileType(s.account, id, t, d["maxVol"] | 60, err);
  } else if (action == "add") {
    ok = accounts::addProfile(s.account, (const char*)(d["name"] | ""), id, err);
    const char* color = d["color"] | "";
    if (ok && *color) accounts::renameProfile(s.account, id, (const char*)(d["name"] | ""), color, err);
  }
  else if (action == "rename") ok = accounts::renameProfile(s.account, id, (const char*)(d["name"] | ""), (const char*)(d["color"] | ""), err);
  else if (action == "remove") {
    ok = accounts::removeProfile(s.account, id, err);
    if (ok) scenes::dropOwner(id.c_str()), moods::dropOwner(id.c_str()), ovr::drop(id.c_str());  // its own scenes and moods go too
  }
  else if (action == "active") {
    std::vector<std::string> ids;
    for (JsonVariant v : d["ids"].as<JsonArray>()) ids.push_back((const char*)(v | ""));
    std::map<std::string, std::string> pins;  // {profile id: PIN} for PIN-protected profiles
    for (JsonPair kv : d["pins"].as<JsonObject>()) pins[kv.key().c_str()] = (const char*)(kv.value() | "");
    ok = accounts::setActiveProfiles(tok, ids, pins, err);
  } else if (action == "pin") {  // {id, pin ("" removes it), current}
    ok = accounts::setProfilePin(s.account, id, (const char*)(d["pin"] | ""), (const char*)(d["current"] | ""), s.role == Role::Admin, err);
  } else return sendErr(r, 400, "Unknown action.");
  if (!ok) return sendErr(r, 400, err.c_str());
  accounts::session(tok, s);
  touchState(false);  // screens pick up the new names and favorites
  return sendJson(r, 200, meJson(s));
}

static esp_err_t hPrefs(httpd_req_t* r) {  // display settings of the screen's first profile
  accounts::Session s;
  if (!requireAccount(r, s)) return ESP_OK;
  if (s.profiles.empty()) return sendErr(r, 404, "No profile picked.");
  if (r->method == HTTP_GET) return sendJson(r, 200, accounts::prefs(s.profiles[0]));
  String b;
  if (int bad = readBody(r, b, 8192)) return sendErr(r, bad, bodyError(bad));
  return accounts::setPrefs(s.profiles[0], b) ? sendJson(r, 200, "{\"ok\":true}") : sendErr(r, 400, "Not valid settings.");
}

// Voice control for the signed-in account (any member): status, a link code for one of its own
// profiles, its links (admins: everyone's) and disconnecting them. Admins also set it up.
static esp_err_t hVoice(httpd_req_t* r) {
  accounts::Session s;
  if (!requireAccount(r, s)) return ESP_OK;
  bool admin = s.role == Role::Admin;
  auto reply = [&]() {
    JsonDocument d;
    JsonObject o = d.to<JsonObject>();
    cloud::voiceJson(s.account, admin, o);
    accounts::profilesJson(s.account, o["profiles"].to<JsonArray>());
    String out;
    serializeJson(d, out);
    return sendJson(r, 200, out);
  };
  if (r->method == HTTP_GET) return reply();
  int bad;
  JsonDocument d = bodyJson(r, bad);
  if (bad) return sendErr(r, bad, bodyError(bad));
  std::string action = (const char*)(d["action"] | "");
  String err;
  if (action == "setup") {
    if (!admin) return sendErr(r, 403, "Only an admin can set up voice control.");
    JsonDocument c;
    c["setup"] = true;
    if (!cloud::configure(c.as<JsonVariantConst>(), err)) return sendErr(r, 400, err);
  } else if (action == "code") {
    std::string prof = (const char*)(d["profile"] | ""), name;
    JsonDocument pd;
    JsonArray mine = pd.to<JsonArray>();
    accounts::profilesJson(s.account, mine);
    bool found = false;
    for (JsonObject p : mine)
      if (prof == (const char*)(p["id"] | "")) found = true, name = (const char*)(p["name"] | "");
    if (!found) return sendErr(r, 403, "Pick one of your own profiles.");
    std::string perr;
    if (!accounts::unlockProfile(s.account, prof, (const char*)(d["pin"] | ""), perr)) return sendErr(r, 403, perr.c_str());
    if (!cloud::requestCode(s.account, prof, name, err)) return sendErr(r, 400, err);
  } else if (action == "reprofile") {  // {link, profile, pin}: a profile of the account that made the link
    std::string link = (const char*)(d["link"] | ""), prof = (const char*)(d["profile"] | ""), owner = cloud::linkAccount(link), name;
    if (owner.empty()) return sendErr(r, 404, "That link isn't on this radio.");
    if (!admin && owner != s.account) return sendErr(r, 403, "Only an admin can change someone else's link.");
    JsonDocument pd;
    JsonArray theirs = pd.to<JsonArray>();
    accounts::profilesJson(owner, theirs);
    bool found = false;
    for (JsonObject p : theirs)
      if (prof == (const char*)(p["id"] | "")) found = true, name = (const char*)(p["name"] | "");
    if (!found) return sendErr(r, 400, "Pick a profile of the account that made this link.");
    std::string perr;
    if (!admin && !accounts::unlockProfile(owner, prof, (const char*)(d["pin"] | ""), perr)) return sendErr(r, 403, perr.c_str());
    if (!cloud::requestReprofile(link, s.account, admin, prof, name, err)) return sendErr(r, 400, err);
  } else if (action == "unlink") {
    if (!cloud::requestUnlink((const char*)(d["link"] | ""), s.account, admin, err)) return sendErr(r, 400, err);
  } else if (action == "refresh") {
    cloud::requestRefresh();
  } else {
    return sendErr(r, 400, "Unknown action.");
  }
  return reply();
}

// ------------------------------------------------------------------ certificate

static std::string tokenHash(const char* key) {
  Preferences p;
  p.begin("secure", true);
  String h = p.getString(key, "");  // settings: callers of tokenHash()
  p.end();
  return h.c_str();
}
static std::string tlsTokenHash() { return tokenHash("tlstok"); }
static std::string sha256Hex(const std::string& s) {
  uint8_t out[32];
  mbedtls_sha256((const unsigned char*)s.data(), s.size(), out, 0);
  return shantyman::toHex(out, 32);
}

// Laptop uploads (pio run -e shantyman-ota -t upload / uploadfs): the firmware or the web files
// image, streamed into flash over HTTPS. An admin session or the upload token (Bearer). The
// web files image keeps your stations, accounts, profiles, certificates and clips. The sender
// gives the image's SHA-256 (X-Image-SHA256, as tools/https_upload.py does); a body that doesn't
// match — a dropped connection, a truncated file — is thrown away before it can be started.
static volatile bool restartAfterUpload = false;
// Restarting the server with a new certificate (or the radio after an upload) runs in a task made
// just for it (mem::OnDemand), not one waiting all day.
static void restartWork();
static mem::OnDemand restartJob("tlsrestart", 8192, restartWork);  // it can make a new certificate
static void wantRestart() {
  restartWanted = true;
  restartJob.kick();
}
static esp_err_t hUpdate(httpd_req_t* r) {
  accounts::Session s;
  bool admin = sessionOf(r, s) && s.role == Role::Admin;
  std::string auth = header(r, "Authorization"), want = tokenHash("updtok");
  bool bearer = auth.rfind("Bearer ", 0) == 0 && !want.empty() && shantyman::sameSecret(sha256Hex(auth.substr(7)), want);
  if (!admin && !bearer) return sendErr(r, 403, "Only an admin (or the upload token) can install firmware.");
  if (!bearer && !confirmed(tokenOf(r))) return askConfirm(r);
  if (fwupdate::installing() || Update.isRunning()) return sendErr(r, 409, "An update is already running.");
  std::string q = r->uri;
  bool fs = shantyman::queryParam(q, "part") == "fs";
  size_t total = r->content_len;
  if (total < 1024) return sendErr(r, 400, "Send the image as the request body.");
  uint8_t wantSum[32];
  if (!shantyman::parseSha256(header(r, "X-Image-SHA256"), wantSum))
    return sendErr(r, 400, "Send the image's SHA-256 in an X-Image-SHA256 header (tools/https_upload.py does).");
  Scratch buf(4096);
  if (!buf.ok()) return sendErr(r, 503, "The radio is short of memory just now: try again in a minute.");
  dial::park();
  fwupdate::Kept kept;
  if (fs) {
    kept = fwupdate::keepUserData();
    if (!kept.ok)
      return sendErr(r, 503, "Not enough memory to keep your files safe while the web files are replaced: nothing was changed. Restart the radio and try again.");
    LittleFS.end();
  }
  bool ok = Update.begin(total, fs ? U_SPIFFS : U_FLASH, -1, LOW, fs ? "spiffs" : nullptr);  // never the downloads space
  mbedtls_sha256_context sha;
  mbedtls_sha256_init(&sha);
  mbedtls_sha256_starts(&sha, 0);
  size_t got = 0;
  int stalls = 0;
  while (ok && got < total) {
    int n = httpd_req_recv(r, buf.chars(), std::min(buf.size(), total - got));
    if (n == HTTPD_SOCK_ERR_TIMEOUT) {
      if (++stalls > MAX_STALLS) ok = false;
      continue;
    }
    if (n <= 0) { ok = false; break; }
    stalls = 0;
    mbedtls_sha256_update(&sha, buf.data(), n);
    if (Update.write(buf.data(), n) != (size_t)n) ok = false;
    got += n;
  }
  uint8_t gotHash[32];
  mbedtls_sha256_finish(&sha, gotHash);
  mbedtls_sha256_free(&sha);
  bool sumOk = !ok || !memcmp(gotHash, wantSum, 32);
  ok = ok && sumOk && Update.end(true);  // a mismatch never reaches end(): nothing is marked bootable
  String err = ok ? "" : !sumOk ? String("checksum mismatch — the image arrived corrupted or incomplete")
                                : String(Update.errorString());
  if (!ok) Update.abort();
  if (fs) {
    LittleFS.begin(true);
    if (!fwupdate::restoreUserData(kept)) log_e("secure: some of your files couldn't be put back: restore a backup if anything's missing");
  }
  if (!ok) return sendErr(r, 400, "Upload failed: " + err);
  if (!fs) rollback::markPending("uploaded from a laptop");
  restartAfterUpload = true;
  restartJob.kick();
  log_event("secure: %s uploaded (%u bytes), restarting", fs ? "web files" : "firmware", (unsigned)total);
  return sendJson(r, 200, "{\"ok\":true,\"restarting\":true}");
}

static esp_err_t hTls(httpd_req_t* r) {
  accounts::Session s;
  bool admin = sessionOf(r, s) && s.role == Role::Admin;
  // A renewal script on another machine may push with "Authorization: Bearer <token>".
  std::string auth = header(r, "Authorization");
  bool bearer = auth.rfind("Bearer ", 0) == 0 && !tlsTokenHash().empty() &&
                shantyman::sameSecret(sha256Hex(auth.substr(7)), tlsTokenHash());
  if (!admin && !bearer) return sendErr(r, 403, "Only an admin can change the certificate.");
  if (r->method != HTTP_GET && !bearer && !confirmed(tokenOf(r))) return askConfirm(r);
  if (r->method == HTTP_GET) {
    if (!admin) return sendJson(r, 200, tls::infoJson());
    JsonDocument o;
    deserializeJson(o, tls::infoJson());
    JsonDocument a;
    deserializeJson(a, acme::statusJson());
    o["acme"] = a.as<JsonObject>();
    String out;
    serializeJson(o, out);
    return sendJson(r, 200, out);
  }
  if (r->method == HTTP_DELETE) {
    if (!admin) return sendErr(r, 403, "Only an admin can remove the certificate.");
    tls::removeUploaded();
    acme::forget();
    wantRestart();
    return sendJson(r, 200, "{\"ok\":true,\"restarting\":true}");
  }
  String b;
  if (int bad = readBody(r, b, 32768)) return sendErr(r, bad, bodyError(bad));
  JsonDocument d;
  if (deserializeJson(d, b)) return sendErr(r, 400, "Send {\"cert\":\"<PEM chain>\",\"key\":\"<PEM key>\"}.");
  // Automatic certificates (Let's Encrypt, renewed by the radio): settings and actions.
  String act = d["action"] | "";
  if (act.startsWith("acme")) {
    if (!admin) return sendErr(r, 403, "Only an admin can change automatic certificates.");
    String err, out;
    if (act == "acme-config") {
      if (!acme::configure(d["acme"], err)) return sendErr(r, 400, err);
      if (d["acme"]["on"] | false) acme::renewNow();
      return sendJson(r, 200, acme::statusJson());
    }
    if (act == "acme-renew") {
      acme::renewNow();
      return sendJson(r, 200, acme::statusJson());
    }
    if (act == "acme-register") {
      if (!acme::registerAcmeDns(d["server"] | "", out, err)) return sendErr(r, 502, err);
      return sendJson(r, 200, out);
    }
    if (act == "acme-test") {
      bool ok = acme::test(out);
      JsonDocument t;
      t["ok"] = ok;
      t["message"] = out;
      String js;
      serializeJson(t, js);
      return sendJson(r, 200, js);
    }
    return sendErr(r, 400, "Unknown action.");
  }
  if (d["action"] == "update-token") {  // admin makes a token for laptop firmware uploads
    if (!admin) return sendErr(r, 403, "Only an admin can make an upload token.");
    uint8_t raw[24];
    esp_fill_random(raw, sizeof raw);
    std::string tok = shantyman::toHex(raw, sizeof raw);
    Preferences p;
    p.begin("secure", false);
    p.putString("updtok", sha256Hex(tok).c_str());
    p.end();
    return sendJson(r, 200, String("{\"token\":\"") + tok.c_str() + "\"}");
  }
  if (d["action"] == "token") {  // admin makes a push token for a renewal script
    if (!admin) return sendErr(r, 403, "Only an admin can make a push token.");
    uint8_t raw[24];
    esp_fill_random(raw, sizeof raw);
    std::string tok = shantyman::toHex(raw, sizeof raw);
    Preferences p;
    p.begin("secure", false);
    p.putString("tlstok", sha256Hex(tok).c_str());
    p.end();
    return sendJson(r, 200, String("{\"token\":\"") + tok.c_str() + "\"}");
  }
  String err;
  if (!tls::install(d["cert"] | "", d["key"] | "", err)) return sendErr(r, 400, err);
  acme::forget();
  wantRestart();
  return sendJson(r, 200, "{\"ok\":true,\"restarting\":true}");
}

// ------------------------------------------------------------------ /api passthrough + files

// Everything else under /api is the radio's own API (port 80 on the loopback address only), with
// the caller's role checked: members and admins with the radio's password, guests with the
// guest session (only the library and station list).
static esp_err_t proxyApi(httpd_req_t* r) {
  accounts::Session s;
  if (!sessionOf(r, s)) return sendJson(r, 401, "{\"login\":true}");
  const char* method = r->method == HTTP_GET ? "GET" : r->method == HTTP_POST ? "POST" : r->method == HTTP_PUT ? "PUT" : "DELETE";
  std::string uri = r->uri, path = shantyman::pathOnly(uri);
  if (!shantyman::requestAllowed(s.role, method, path.c_str())) return sendErr(r, 403, "Not allowed for your account.");
  if (s.role == Role::Admin && shantyman::requestNeedsConfirm(method, path.c_str()) && !confirmed(tokenOf(r))) return askConfirm(r);
  if (shantyman::crossSiteApiRequest(header(r, "Sec-Fetch-Site"), header(r, "Sec-Fetch-Mode")))
    return sendErr(r, 403, "Not from this radio's page.");
  String body;
  // The radio's own limits: announcement recordings up to 400 kB, your own display effects 256 kB,
  // and a backup file (which holds those effects). Everything else is small.
  size_t maxBody = path == "/api/announce"    ? 420 * 1024
                   : path == "/api/viscustom" ? 264 * 1024
                   : path == "/api/restore"   ? 1024 * 1024
                                              : 131072;
  if (int bad = r->content_len ? readBody(r, body, maxBody) : 0) return sendErr(r, bad, bodyError(bad));
  if (s.role == Role::Guest) uri += std::string(uri.find('?') == std::string::npos ? "?" : "&") + "t=" + web::guestToken().c_str();
  HTTPClient http;
  http.setTimeout(20000);
  http.begin(String("http://127.0.0.1") + uri.c_str());
  if (s.role != Role::Guest) http.setAuthorization("shantyman", web::password().c_str());
  std::string ct = header(r, "Content-Type");
  if (!ct.empty()) http.addHeader("Content-Type", ct.c_str());
  const char* keep[] = {"Content-Type"};
  http.collectHeaders(keep, 1);
  int code = http.sendRequest(method, body);
  String type = http.header("Content-Type");
  String out = code > 0 ? http.getString() : String("{\"error\":\"the radio didn't answer\"}");
  http.end();
  return send(r, code > 0 ? code : 502, type.length() ? type.c_str() : "application/json", out);
}

static const char* mimeOf(const std::string& p) {
  auto ends = [&](const char* e) { return p.size() >= strlen(e) && p.compare(p.size() - strlen(e), strlen(e), e) == 0; };
  if (ends(".html")) return "text/html; charset=utf-8";
  if (ends(".js")) return "application/javascript";
  if (ends(".json")) return "application/json";
  if (ends(".svg")) return "image/svg+xml";
  if (ends(".css")) return "text/css";
  if (ends(".wav")) return "audio/wav";
  if (ends(".mp3")) return "audio/mpeg";
  if (ends(".png")) return "image/png";
  return "application/octet-stream";
}

static esp_err_t serveFile(httpd_req_t* r) {
  std::string path = shantyman::pathOnly(r->uri);
  if (path == "/") path = "/display.html";  // one page for every screen; it loads index.html into its panel
  if (!shantyman::publicAssetPath(path)) return sendErr(r, 404, "Not found.");
  // The app's pages only to a signed-in browser (or a guest's): anyone else gets the sign-in page
  // at the same address, so nothing of the app shows before signing in. Signing in reloads it.
  // (Everything the pages show comes over the API and the live connection, which check too; this
  // is so a stranger sees a sign-in page, not an empty radio.) ?demo is the preview with made-up data.
  bool signin = false;
  if (path == "/display.html" || path == "/index.html") {
    accounts::Session s;
    bool demo = shantyman::queryHasKey(r->uri, "demo");
    if (!demo && !sessionOf(r, s)) {
      path = "/signin.html";
      signin = true;
    }
  }
  // Only the app's own files, by a strict allowlist: the filesystem also holds the radio's
  // data (certificate key, accounts, sessions), and it treats "//x" or "/./x" as "/x".
  if (settings::filesPaused()) return sendErr(r, 503, "The radio is updating its web files: try again in a minute.");
  File f = LittleFS.open(path.c_str(), "r");
  if (!f || f.isDirectory()) return sendErr(r, 404, "Not found.");
  Scratch buf(4096);
  if (!buf.ok()) return sendErr(r, 503, "The radio is short of memory just now: try again in a minute.");
  // A fingerprint of the file, so the browser can keep its copy and only ask whether it changed:
  // reading the file here takes milliseconds, sending it again over Wi-Fi takes seconds (and the
  // server answers one request at a time). Still checked on every load, so new web files show at once.
  uint32_t crc = 0;
  size_t n;
  while ((n = f.read(buf.data(), buf.size())) > 0) crc = esp_rom_crc32_le(crc, buf.data(), n);
  char etag[24];
  snprintf(etag, sizeof etag, "\"%08lx-%lx\"", (unsigned long)crc, (unsigned long)f.size());
  // The sign-in page stands in for another page: never kept, so the real page shows once signed in.
  httpd_resp_set_hdr(r, "Cache-Control", signin ? "no-store" : "no-cache");
  if (!signin) httpd_resp_set_hdr(r, "ETag", etag);
  if (!signin && header(r, "If-None-Match") == etag) {
    f.close();
    httpd_resp_set_status(r, "304 Not Modified");
    return httpd_resp_send(r, nullptr, 0);
  }
  f.seek(0);
  httpd_resp_set_type(r, mimeOf(path));
  while ((n = f.read(buf.data(), buf.size())) > 0)
    if (httpd_resp_send_chunk(r, buf.chars(), n) != ESP_OK) {
      f.close();
      return ESP_FAIL;
    }
  f.close();
  return httpd_resp_send_chunk(r, nullptr, 0);
}

// What the WiiM fetches from the radio (it has no sign-in): the library queue playlist and the
// spoken announcements, passed through from the radio's own server and streamed as they come.
static esp_err_t proxyPublic(httpd_req_t* r) {
  Scratch buf(2048);
  if (!buf.ok()) return sendErr(r, 503, "The radio is short of memory just now: try again in a minute.");
  HTTPClient http;
  http.setTimeout(20000);
  http.begin(String("http://127.0.0.1") + r->uri);
  const char* keep[] = {"Content-Type"};
  http.collectHeaders(keep, 1);
  int code = http.GET();
  if (code <= 0) { http.end(); return sendErr(r, 502, "The radio didn't answer."); }
  String type = http.header("Content-Type");
  char status[16];
  snprintf(status, sizeof status, "%d", code);
  httpd_resp_set_status(r, code == 200 ? "200 OK" : code == 404 ? "404 Not Found" : status);
  httpd_resp_set_type(r, type.length() ? type.c_str() : "application/octet-stream");
  WiFiClient* in = http.getStreamPtr();
  int left = http.getSize();  // -1 when the length isn't known
  uint32_t idle = millis();
  while (http.connected() && (left > 0 || left == -1)) {
    size_t n = in->available();
    if (!n) { if (millis() - idle > 5000) break; delay(2); continue; }
    if (n > buf.size()) n = buf.size();
    if (left > 0 && n > (size_t)left) n = left;  // never past the length the radio announced
    n = in->readBytes(buf.data(), n);
    if (!n) continue;
    idle = millis();
    if (httpd_resp_send_chunk(r, buf.chars(), n) != ESP_OK) { http.end(); return ESP_FAIL; }
    if (left > 0) left -= n;
  }
  http.end();
  return httpd_resp_send_chunk(r, nullptr, 0);
}

static void handleWsCommand(const accounts::Session& s, const std::string& text);

// A button press sent as an ordinary request, for a screen whose live connection won't open (some
// phone browsers refuse the radio's certificate for it even after "proceed anyway"). The same
// checks as the live connection: signed in, allowed for the role, the password for risky ones.
static esp_err_t hCmd(httpd_req_t* r) {
  accounts::Session s;
  std::string tok;
  if (!sessionOf(r, s, &tok)) return sendJson(r, 401, "{\"login\":true}");
  if (s.account.empty() && !state.guestOn) return sendErr(r, 403, "Guest access is turned off.");
  if (shantyman::crossSiteApiRequest(header(r, "Sec-Fetch-Site"), header(r, "Sec-Fetch-Mode")))
    return sendErr(r, 403, "Not from this radio's page.");
  String body;
  if (int bad = readBody(r, body, 1024)) return sendErr(r, bad, bodyError(bad));
  JsonDocument d;
  if (deserializeJson(d, body)) return sendErr(r, 400, "Bad request.");
  const char* c = d["cmd"] | "";
  if (s.role == Role::Admin && shantyman::commandNeedsConfirm(c) && !confirmed(tok)) return askConfirm(r);
  handleWsCommand(s, std::string(body.c_str(), body.length()));
  return sendJson(r, 200, "{\"ok\":true}");
}

// The state the live connection would push, for the same screens: fetched every few seconds while
// it's down. Guests get the trimmed copy; signed-in screens get their profiles' part too.
static esp_err_t hState(httpd_req_t* r) {
  accounts::Session s;
  if (!sessionOf(r, s)) return sendJson(r, 401, "{\"login\":true}");
  if (s.account.empty() && !state.guestOn) return sendErr(r, 403, "Guest access is turned off.");
  String js = web::stateSnapshot();
  if (s.account.empty()) js = web::guestStateJson(js);
  if (js.length() < 2) return sendErr(r, 503, "The radio is busy. Try again.");
  String my = accounts::personalJson(s);
  js.remove(js.length() - 1);
  js += ",\"my\":";
  js += my.length() ? my : String("{}");
  js += "}";
  return sendJson(r, 200, js);
}

// The radio's own certificate authority, for a phone to install (Settings: "Trust this radio").
// No sign-in: it's needed before the phone trusts the radio, and it holds nothing secret.
static esp_err_t hCaCert(httpd_req_t* r) {
  std::string der = tls::caDer();
  if (der.empty()) return sendErr(r, 404, "The radio uses an uploaded certificate: there's nothing to install.");
  // Android: a plain file, so Chrome saves it to Downloads for Settings to install (labelled a CA
  // certificate, Chrome hands it to Android, which refuses it: "This certificate from null must be
  // installed in Settings"). Everyone else, including iPhones, needs the label to be offered the install.
  char ua[160] = "";
  httpd_req_get_hdr_value_str(r, "User-Agent", ua, sizeof ua);
  httpd_resp_set_type(r, strstr(ua, "Android") ? "application/octet-stream" : "application/x-x509-ca-cert");
  httpd_resp_set_hdr(r, "Content-Disposition", "attachment; filename=\"shantyman-radio.crt\"");
  httpd_resp_set_hdr(r, "Cache-Control", "no-store");
  return httpd_resp_send(r, der.data(), der.size());
}

static esp_err_t hAny(httpd_req_t* r) {
  std::string path = shantyman::pathOnly(r->uri);
  if (path == "/api/cmd" && r->method == HTTP_POST) return hCmd(r);
  if (path == "/api/state" && r->method == HTTP_GET) return hState(r);
  if (path == "/radio.crt" && r->method == HTTP_GET) return hCaCert(r);
  if (r->method == HTTP_GET && (path == "/api/lib/queue.m3u" || path.rfind("/announce/", 0) == 0)) return proxyPublic(r);
  if (path.rfind("/api/", 0) == 0) return proxyApi(r);
  if (r->method != HTTP_GET) return sendErr(r, 404, "Not found.");
  return serveFile(r);
}

// ------------------------------------------------------------------ WebSocket

static void handleWsCommand(const accounts::Session& s, const std::string& text) {
  JsonDocument d;
  if (deserializeJson(d, text)) return;
  const char* c = d["cmd"] | "";
  // Favorites belong to the screen's first profile; guests and the house list use the radio's.
  if (!s.account.empty() && !s.profiles.empty() && (!strcmp(c, "favorite") || !strcmp(c, "favRemove"))) {
    const char* band = shantyman::bandInfo(state.band).name;
    uint32_t khz = !strcmp(c, "favRemove") ? (uint32_t)(d["khz"] | 0) : state.currentKhz();
    bool isFav = false;
    for (uint32_t k : accounts::favorites(s.profiles[0], band)) isFav |= k == khz;
    if (!strcmp(c, "favorite") || isFav) accounts::toggleFavorite(s.profiles[0], band, khz);
    touchState(false);
    return;
  }
  std::string csv;  // the screen's active profiles: their own scenes and moods
  for (auto& p : s.profiles) csv += (csv.empty() ? "" : ",") + p;
  web::enqueueCommand(text.c_str(), (uint8_t)s.role, csv.c_str());
}

static esp_err_t hWs(httpd_req_t* r) {
  int fd = httpd_req_to_sockfd(r);
  if (r->method == HTTP_GET) {  // handshake done: only signed-in screens and guests stay
    accounts::Session s;
    std::string tok;
    if (!sessionOf(r, s, &tok)) return ESP_FAIL;
    xSemaphoreTake(cmu, portMAX_DELAY);
    clients[fd] = {tok};
    xSemaphoreGive(cmu);
    touchState(false);  // a full state push for the newcomer
    return ESP_OK;
  }
  httpd_ws_frame_t f = {};
  f.type = HTTPD_WS_TYPE_TEXT;
  if (httpd_ws_recv_frame(r, &f, 0) != ESP_OK) return ESP_FAIL;
  if (f.len > 1024) return ESP_FAIL;  // its payload isn't read: close rather than lose the framing
  if (f.type != HTTPD_WS_TYPE_TEXT || f.len == 0) return ESP_OK;
  std::string text(f.len, '\0');
  f.payload = (uint8_t*)&text[0];
  if (httpd_ws_recv_frame(r, &f, f.len) != ESP_OK) return ESP_FAIL;
  std::string tok;
  xSemaphoreTake(cmu, portMAX_DELAY);
  auto it = clients.find(fd);
  if (it != clients.end()) tok = it->second.token;
  xSemaphoreGive(cmu);
  accounts::Session s;
  if (tok.empty() || !accounts::session(tok, s)) return ESP_FAIL;
  if (s.account.empty() && !state.guestOn) return ESP_FAIL;
  if (s.role == Role::Admin) {  // a risky command waits for the password: the screen is told to ask
    JsonDocument d;
    const char* c = deserializeJson(d, text) ? "" : (const char*)(d["cmd"] | "");
    if (shantyman::commandNeedsConfirm(c) && !confirmed(tok)) {
      std::string msg = std::string("{\"type\":\"confirm\",\"cmd\":\"") + c + "\"}";  // c is one of the fixed names
      httpd_ws_frame_t o = {};
      o.type = HTTPD_WS_TYPE_TEXT;
      o.payload = (uint8_t*)msg.data();
      o.len = msg.size();
      httpd_ws_send_frame(r, &o);
      return ESP_OK;
    }
  }
  handleWsCommand(s, text);
  return ESP_OK;
}

// An update queued for one screen. It runs later in the server's own task: by then that socket
// may have closed and its number gone to someone else, so it's sent only if the socket is still a
// WebSocket signed in with the same session.
static void releaseMusic(int fd, const std::string& token);
struct Out {
  httpd_handle_t h;
  int fd;
  std::string token;
  std::string data;
  bool music = false;
};
// The newest visualizer numbers (under cmu). A screen's send picks them up when it actually goes
// out, so what arrives is current, not whatever was waiting in the queue.
static std::string latestMusic;
static void sendWork(void* arg) {
  std::unique_ptr<Out> o((Out*)arg);
  xSemaphoreTake(cmu, portMAX_DELAY);
  auto it = clients.find(o->fd);
  bool same = it != clients.end() && it->second.token == o->token;
  if (same && o->music) o->data = latestMusic;
  xSemaphoreGive(cmu);
  if (same && httpd_ws_get_fd_info(o->h, o->fd) == HTTPD_WS_CLIENT_WEBSOCKET) {
    httpd_ws_frame_t f = {};
    f.type = HTTPD_WS_TYPE_TEXT;
    f.payload = (uint8_t*)o->data.data();
    f.len = o->data.size();
    httpd_ws_send_frame_async(o->h, o->fd, &f);
  }
  if (o->music) releaseMusic(o->fd, o->token);  // sent (or the screen's gone): it can have the next one
}
// One visualizer send waiting per screen at most: on a slow link they'd otherwise pile up in the
// server's one task and every page request would wait behind them. The page eases toward the newest
// numbers it has (vis.js) and counts beats, so a skipped update loses nothing.
static bool claimMusic(int fd, const std::string& token) {
  xSemaphoreTake(cmu, portMAX_DELAY);
  auto c = clients.find(fd);
  bool ok = c != clients.end() && c->second.token == token && !c->second.musicPending;
  if (ok) c->second.musicPending = true;
  xSemaphoreGive(cmu);
  return ok;
}
static void releaseMusic(int fd, const std::string& token) {
  xSemaphoreTake(cmu, portMAX_DELAY);
  auto c = clients.find(fd);
  if (c != clients.end() && c->second.token == token) c->second.musicPending = false;
  xSemaphoreGive(cmu);
}

// Live clients only (a closed socket is dropped here). Caller holds srvMu.
static std::vector<std::pair<int, std::string>> liveClients(httpd_handle_t h) {
  std::vector<std::pair<int, std::string>> v;
  xSemaphoreTake(cmu, portMAX_DELAY);
  try {
    for (auto it = clients.begin(); it != clients.end();) {
      if (httpd_ws_get_fd_info(h, it->first) != HTTPD_WS_CLIENT_WEBSOCKET) {
        it = clients.erase(it);
        continue;
      }
      v.push_back({it->first, it->second.token});
      ++it;
    }
  } catch (const std::bad_alloc&) {  // the lock must go back; the screens left out get the next update
    log_e("secure: out of memory listing the screens to update");
  }
  xSemaphoreGive(cmu);
  return v;
}

void broadcastState(const String& js) {
  std::lock_guard<std::mutex> l(srvMu);
  httpd_handle_t h = srv;
  if (!h || js.length() < 2) return;
  std::map<std::string, String> cache;  // one personal part per signed-in screen setup
  String guestJs;                        // guests get a trimmed copy (made once, if any are connected)
  for (auto& c : liveClients(h)) {
    // Out of memory for one screen's update: it gets the next one (no lock is held here).
    try {
      accounts::Session s;
      if (!accounts::session(c.second, s) || (s.account.empty() && !state.guestOn)) {
        httpd_sess_trigger_close(h, c.first);
        continue;
      }
      std::string key = s.account + "|";
      for (auto& p : s.profiles) key += p + ",";
      if (!cache.count(key)) cache[key] = accounts::personalJson(s);
      const String* base = &js;
      if (s.account.empty()) {
        if (guestJs.isEmpty()) guestJs = web::guestStateJson(js);
        base = &guestJs;
      }
      if (base->length() < 2) continue;
      Out* o = new Out{h, c.first, c.second, std::string(base->c_str(), base->length() - 1) + ",\"my\":" + cache[key].c_str() + "}"};
      if (httpd_queue_work(h, sendWork, o) != ESP_OK) delete o;
    } catch (const std::bad_alloc&) {
      log_e("secure: out of memory updating a screen; it gets the next update");
    }
  }
}

void broadcastMusic(const char* js) {
  std::lock_guard<std::mutex> l(srvMu);
  httpd_handle_t h = srv;
  if (!h) return;
  xSemaphoreTake(cmu, portMAX_DELAY);
  try {
    latestMusic = js;
  } catch (const std::bad_alloc&) {
  }
  xSemaphoreGive(cmu);
  for (auto& c : liveClients(h)) {
    if (!claimMusic(c.first, c.second)) continue;  // one still waiting: it'll carry these numbers
    Out* o = nullptr;
    try {
      o = new Out{h, c.first, c.second, std::string(), true};
    } catch (const std::bad_alloc&) {
      releaseMusic(c.first, c.second);
      log_e("secure: out of memory updating a screen; it gets the next update");
      continue;
    }
    if (httpd_queue_work(h, sendWork, o) != ESP_OK) {
      releaseMusic(c.first, c.second);
      delete o;
    }
  }
}

// ------------------------------------------------------------------ server


// Every handler goes through this: requests that change something (and WebSocket handshakes)
// from a page on another site are refused. The session cookie is SameSite=Lax already; this
// also covers sibling sites on the same domain. Requests with no Origin header (curl, the
// laptop upload and certificate scripts) aren't from a browser page and pass.
static esp_err_t guarded(httpd_req_t* r) {
  auto fn = (esp_err_t (*)(httpd_req_t*))r->user_ctx;
  bool handshakeOrChange = r->method != HTTP_GET || httpd_req_get_hdr_value_len(r, "Upgrade") > 0;
  if (r->method != HTTP_GET && r->method != HTTP_POST && r->method != HTTP_PUT && r->method != HTTP_DELETE)
    return fn(r);  // WebSocket frames (no headers to check; their handshake was)
  if (handshakeOrChange && !shantyman::sameOrigin(header(r, "Origin"), header(r, "Host"))) {
    if (r->method == HTTP_GET) return ESP_FAIL;
    return sendErr(r, 403, "Not from this radio's page.");
  }
  // The server answers one request at a time, so a slow one holds up the whole page: name it.
  // (Uploads are slow by nature and aren't counted.)
  uint32_t t0 = millis();
  esp_err_t e = fn(r);
  uint32_t ms = millis() - t0;
  bool wsOpen = r->method == HTTP_GET && handshakeOrChange;  // a WebSocket stays open: not slow
  if (ms > 1500 && r->content_len < 16 * 1024 && !wsOpen) log_w("web: %s took %u ms", r->uri, (unsigned)ms);
  return e;
}

static httpd_handle_t building = nullptr;  // the server start() is setting up
static void reg(const char* uri, httpd_method_t m, esp_err_t (*fn)(httpd_req_t*), bool ws = false) {
  httpd_uri_t u = {};
  u.uri = uri;
  u.method = m;
  u.handler = guarded;
  u.user_ctx = (void*)fn;
  u.is_websocket = ws;
  httpd_register_uri_handler(building, &u);
}

static bool start() {
  httpd_config_t c = HTTPD_DEFAULT_CONFIG();
  const String certPem = tls::certPem(), keyPem = tls::keyPem();  // the server copies them when it starts
  tlsserver::Config t;
  t.cert = (const uint8_t*)certPem.c_str();
  t.certLen = certPem.length() + 1;
  t.key = (const uint8_t*)keyPem.c_str();
  t.keyLen = keyPem.length() + 1;
  // Handshakes run beside the server (tls_server.cpp), so a connection that says nothing (browsers
  // open spare ones ahead of time) holds up no one; it's dropped after this long. 10 s: on a Wi-Fi
  // link that loses packets in bursts, a real handshake was seen taking over 3 s and some ran past 5.
  t.handshakeMs = 10000;
  c.server_port = 443;
  c.max_uri_handlers = 40;
  c.max_open_sockets = 8;
  c.lru_purge_enable = true;
  // A browser that vanished (a phone leaving the Wi-Fi) leaves its connection open on our side until
  // the slot is needed. Probing idle connections frees those within about 25 s, so they don't sit on
  // sockets the radio's own requests need (16 in all).
  c.keep_alive_enable = true;
  c.keep_alive_idle = 10;
  c.keep_alive_interval = 5;
  c.keep_alive_count = 3;
  c.stack_size = 10240;  // under 3 KB used at its deepest; mem::checkStacks watches it
  c.ctrl_port = 32770;
  c.uri_match_fn = httpd_uri_match_wildcard;
  if (tlsserver::start(&building, c, t) != ESP_OK) {
    building = nullptr;
    log_e("secure: HTTPS server didn't start");
    return false;
  }
  reg("/api/me", HTTP_GET, hMe);
  reg("/api/token", HTTP_GET, hToken);
  reg("/api/login", HTTP_POST, hLogin);
  reg("/api/logout", HTTP_POST, hLogout);
  reg("/api/first-account", HTTP_POST, hSetup);
  reg("/api/guest", HTTP_GET, hGuestApi);
  reg("/api/guestcode", HTTP_GET, hGuestCode);
  reg("/api/guestcode", HTTP_POST, hGuestCode);
  reg("/guest", HTTP_GET, hGuestPage);
  reg("/api/accounts", HTTP_GET, hAccounts);
  reg("/api/accounts", HTTP_POST, hAccounts);
  reg("/api/profiles", HTTP_GET, hProfiles);
  reg("/api/profiles", HTTP_POST, hProfiles);
  reg("/api/voice", HTTP_GET, hVoice);
  reg("/api/voice", HTTP_POST, hVoice);
  reg("/api/me/prefs", HTTP_GET, hPrefs);
  reg("/api/me/prefs", HTTP_PUT, hPrefs);
  reg("/api/update", HTTP_POST, hUpdate);
  reg("/api/recover", HTTP_POST, hRecover);
  reg("/api/confirm", HTTP_POST, hConfirm);
  reg("/api/sessions", HTTP_GET, hSessions);
  reg("/api/sessions", HTTP_POST, hSessions);
  reg("/api/diag", HTTP_GET, hDiag);
  reg("/api/diag", HTTP_POST, hDiag);
  reg("/api/diag/log", HTTP_GET, hDiagLog);
  reg("/api/tls", HTTP_GET, hTls);
  reg("/api/tls", HTTP_PUT, hTls);
  reg("/api/tls", HTTP_POST, hTls);
  reg("/api/tls", HTTP_DELETE, hTls);
  reg("/ws", HTTP_GET, hWs, true);
  reg("/wsg", HTTP_GET, hWs, true);
  reg("/*", HTTP_GET, hAny);
  reg("/*", HTTP_POST, hAny);
  reg("/*", HTTP_PUT, hAny);
  reg("/*", HTTP_DELETE, hAny);
  {
    std::lock_guard<std::mutex> l(srvMu);
    srv = building;  // ready: the main loop may send to it now
  }
  building = nullptr;
  if (!mdns_service_exists("_https", "_tcp", nullptr)) MDNS.addService("https", "tcp", 443);  // netcfg::startMdns adds it too
  log_event("secure: HTTPS on port 443");
  return true;
}

void reloadCertificate() { wantRestart(); }

void endGuestSessions(bool namedLinksToo) {
  accounts::endGuestSessions(namedLinksToo);  // their screens close on the next state push
  touchState(false);
}

void endLinkSessions(const String& link) {
  accounts::endLinkSessions(link.c_str());
  touchState(false);
}

bool restoreFrom(JsonVariantConst in) {
  bool ok = true;
  if (in["accounts"].is<JsonObjectConst>()) ok = accounts::importJson(in["accounts"]) && ok;
  if (in["acme"].is<JsonObjectConst>()) acme::importJson(in["acme"]);
  if (in["tls"]["cert"].is<const char*>()) {
    String err;
    if (tls::install(in["tls"]["cert"] | "", in["tls"]["key"] | "", err)) wantRestart();
    else ok = false;
  }
  return ok;
}

void addAlerts(JsonArray out) { acme::addAlerts(out); }

static void restartWork() {  // a new certificate: restart the server with it
  vTaskDelay(pdMS_TO_TICKS(1000));
  if (restartAfterUpload) {
    vTaskDelay(pdMS_TO_TICKS(1000));  // let the answer go out
    ESP.restart();
  }
  if (!restartWanted) return;
  restartWanted = false;
  vTaskDelay(pdMS_TO_TICKS(500));  // let the response go out
  httpd_handle_t old;
  {
    std::lock_guard<std::mutex> l(srvMu);
    old = srv;
    srv = nullptr;
  }
  xSemaphoreTake(cmu, portMAX_DELAY);
  clients.clear();
  xSemaphoreGive(cmu);
  if (old) tlsserver::stop(old);
  tls::ensure(netcfg::hostName(), netlink::ip().toString());
  start();
}

void begin() {
  static bool started = false;
  if (started) return;
  started = true;
  cmu = xSemaphoreCreateMutex();
  mem::mustStart(cmu, "HTTPS (lock)");  // accounts are loaded at start (main.cpp)
  if (!tls::ensure(netcfg::hostName(), netlink::ip().toString())) {
    log_e("secure: no certificate, HTTPS off");
    return;
  }
  start();
  acme::begin();
}

}  // namespace secure

