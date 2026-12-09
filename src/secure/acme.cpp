#define MBEDTLS_ALLOW_PRIVATE_ACCESS  // the account key's public point, for the JWK
#include "../http_util.h"
#include "../logbuf.h"
#include "acme.h"

#include <HTTPClient.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WiFiClientSecure.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecp.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_csr.h>
#include <freertos/timers.h>
#include <time.h>

#include <string>
#include <utility>
#include <vector>

#include "acme_logic.h"
#include "config.h"
#include "fw_update.h"
#include "secure.h"
#include "tls.h"
#include "cloud.h"
#include "../mem.h"
#include "../settings.h"

namespace acme {

using shantyman::b64url;

static const char* LE_PROD = "https://acme-v02.api.letsencrypt.org/directory";
static const char* LE_STAGING = "https://acme-staging-v02.api.letsencrypt.org/directory";
static const char* ACCOUNT_KEY = "/tls/acme-account.pem";

// ------------------------------------------------------------------ settings and progress
struct Cfg {
  bool on = false, staging = false;
  String domain, email, provider = "cloudflare";
  String cfToken, writeName;                         // Cloudflare
  String adServer = "https://auth.acme-dns.io", adUser, adKey, adSub, adFull;  // acme-dns
  String issued;                                     // domain our current certificate is for
};
static Cfg cfg;
static SemaphoreHandle_t lock() {  // there from first use: the radio's alerts ask before begin()
  static SemaphoreHandle_t m = mem::mustLock("certificates (lock)");
  return m;
}
struct Lock {
  Lock() { xSemaphoreTake(lock(), portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(lock()); }
};
static volatile bool wantNow = false, working = false;
static String step, lastError;
static time_t lastTry = 0, lastOk = 0, nextAt = 0;
static int failures = 0;

static void load() {
  Preferences p;
  p.begin("acme", true);
  cfg.on = p.getBool("on", false);
  cfg.staging = p.getBool("staging", false);
  cfg.domain = p.getString("domain", "");
  cfg.email = p.getString("email", "");
  cfg.provider = p.getString("prov", "cloudflare");
  cfg.cfToken = p.getString("cfTok", "");
  cfg.writeName = p.getString("write", "");
  cfg.adServer = p.getString("adSrv", "https://auth.acme-dns.io");
  cfg.adUser = p.getString("adUser", "");
  cfg.adKey = p.getString("adKey", "");
  cfg.adSub = p.getString("adSub", "");
  cfg.adFull = p.getString("adFull", "");
  cfg.issued = p.getString("issued", "");
  lastOk = p.getULong("lastOk", 0);
  p.end();
}
static void save() {
  Preferences p;
  p.begin("acme", false);
  p.putBool("on", cfg.on);
  p.putBool("staging", cfg.staging);
  p.putString("domain", cfg.domain);
  p.putString("email", cfg.email);
  p.putString("prov", cfg.provider);
  p.putString("cfTok", cfg.cfToken);
  p.putString("write", cfg.writeName);
  p.putString("adSrv", cfg.adServer);
  p.putString("adUser", cfg.adUser);
  p.putString("adKey", cfg.adKey);
  p.putString("adSub", cfg.adSub);
  p.putString("adFull", cfg.adFull);
  p.putString("issued", cfg.issued);
  p.putULong("lastOk", (uint32_t)lastOk);
  p.end();
}
static void setStep(const String& s) {
  Lock l;
  step = s;
  log_event("acme: %s", s.c_str());
}

// ------------------------------------------------------------------ HTTPS client
struct Resp {
  int code = 0;
  String body, nonce, location;
};
using Headers = std::vector<std::pair<String, String>>;

static Resp request(const char* method, const String& url, const String& body = "", const char* ctype = nullptr,
                    const Headers& hdrs = {}) {
  Resp r;
  WiFiClientSecure tls;
  tls.setCACertBundle(fwupdate::caBundle(), fwupdate::caBundleLen());
  tls.setTimeout(20);
  HTTPClient h;
  h.setUserAgent("ShantymanRadio/" FW_VERSION);
  h.setTimeout(20000);
  if (!h.begin(tls, url)) {
    r.body = "can't open " + url;
    return r;
  }
  const char* keep[] = {"Replay-Nonce", "Location"};
  h.collectHeaders(keep, 2);
  if (ctype) h.addHeader("Content-Type", ctype);
  for (auto& kv : hdrs) h.addHeader(kv.first, kv.second);
  r.code = h.sendRequest(method, (uint8_t*)body.c_str(), body.length());
  if (r.code > 0) {
    if (!httpcap::body(h, 64 * 1024, r.body)) r.code = -1, r.body = "The reply was too big.";  // a certificate chain is under 16 kB
    r.nonce = h.header("Replay-Nonce");
    r.location = h.header("Location");
  } else r.body = HTTPClient::errorToString(r.code);
  h.end();
  return r;
}

// A short reason from an error response (ACME problem documents, Cloudflare errors).
static String why(const Resp& r) {
  if (r.code <= 0) return "network: " + r.body;
  JsonDocument d;
  if (!deserializeJson(d, r.body)) {
    if (d["detail"].is<const char*>()) return String(d["detail"].as<const char*>());
    if (d["errors"][0]["message"].is<const char*>()) return String(d["errors"][0]["message"].as<const char*>());
    if (d["error"].is<const char*>()) return String(d["error"].as<const char*>());
  }
  return "HTTP " + String(r.code);
}

// ------------------------------------------------------------------ keys
struct Rng {
  mbedtls_entropy_context ent;
  mbedtls_ctr_drbg_context drbg;
  Rng() {
    mbedtls_entropy_init(&ent);
    mbedtls_ctr_drbg_init(&drbg);
    mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, (const unsigned char*)"shantyman-acme", 14);
  }
  ~Rng() {
    mbedtls_ctr_drbg_free(&drbg);
    mbedtls_entropy_free(&ent);
  }
};

static bool newKey(mbedtls_pk_context& pk, Rng& rng) {
  return !mbedtls_pk_setup(&pk, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) &&
         !mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(pk), mbedtls_ctr_drbg_random, &rng.drbg);
}
static String keyToPem(mbedtls_pk_context& pk) {
  Scratch buf(1024);
  if (!buf.ok()) return "";
  memset(buf.data(), 0, buf.size());
  if (mbedtls_pk_write_key_pem(&pk, buf.data(), buf.size())) return "";
  return String(buf.chars());
}

// The ACME account key lives in /tls (never served); made once.
struct Account {
  mbedtls_pk_context pk;
  uint8_t x[32], y[32];
  Account() { mbedtls_pk_init(&pk); }
  ~Account() { mbedtls_pk_free(&pk); }
  bool load(Rng& rng, String& err) {
    String pem;
    // One that's there but couldn't be read (out of memory) is never replaced by a new one.
    if (settings::readText(ACCOUNT_KEY, pem) == settings::Read::Failed) {
      err = "The saved ACME account key couldn't be read (the radio is short of memory): try again later.";
      return false;
    }
    if (pem.length()) {
      if (mbedtls_pk_parse_key(&pk, (const unsigned char*)pem.c_str(), pem.length() + 1, nullptr, 0, mbedtls_ctr_drbg_random, &rng.drbg)) {
        err = "The saved ACME account key doesn't load.";
        return false;
      }
    } else {
      if (!newKey(pk, rng)) {
        err = "Couldn't make an account key.";
        return false;
      }
      String made = keyToPem(pk);
      if (made.isEmpty() || !settings::saveFile(ACCOUNT_KEY, made)) {
        err = "Couldn't save the account key.";
        return false;
      }
    }
    mbedtls_ecp_keypair* kp = mbedtls_pk_get_type(&pk) == MBEDTLS_PK_ECKEY ? mbedtls_pk_ec(pk) : nullptr;  // an RSA file has none
    uint8_t pt[65];
    size_t n = 0;
    if (!kp || mbedtls_ecp_point_write_binary(&kp->grp, &kp->Q, MBEDTLS_ECP_PF_UNCOMPRESSED, &n, pt, sizeof pt) || n != 65) {
      err = "The account key isn't P-256.";
      return false;
    }
    memcpy(x, pt + 1, 32);
    memcpy(y, pt + 33, 32);
    return true;
  }
};

// ------------------------------------------------------------------ ACME protocol
struct Acme {
  Rng rng;
  Account acct;
  String newNonceUrl, newAccountUrl, newOrderUrl, nonce, kid;

  bool directory(const char* url, String& err) {
    Resp r = request("GET", url);
    JsonDocument d;
    if (r.code != 200 || deserializeJson(d, r.body)) {
      err = "Let's Encrypt didn't answer (" + why(r) + ").";
      return false;
    }
    newNonceUrl = d["newNonce"] | "";
    newAccountUrl = d["newAccount"] | "";
    newOrderUrl = d["newOrder"] | "";
    return newNonceUrl.length() && newAccountUrl.length() && newOrderUrl.length();
  }

  String sign(const String& url, const String& payload, bool useJwk) {
    JsonDocument p;
    p["alg"] = "ES256";
    p["nonce"] = nonce;
    p["url"] = url;
    std::string jwk = shantyman::ecJwk(acct.x, acct.y);
    if (useJwk) {
      JsonDocument j;
      deserializeJson(j, jwk.c_str());
      p["jwk"] = j.as<JsonObject>();
    } else p["kid"] = kid;
    String prot;
    serializeJson(p, prot);
    std::string input = b64url(std::string(prot.c_str())) + "." + b64url(std::string(payload.c_str()));
    uint8_t hash[32], der[80], raw[64];
    shantyman::sha256((const uint8_t*)input.data(), input.size(), hash);
    size_t dl = 0;
    if (mbedtls_pk_sign(&acct.pk, MBEDTLS_MD_SHA256, hash, 32, der, sizeof der, &dl, mbedtls_ctr_drbg_random, &rng.drbg) ||
        !shantyman::derSigToRaw(der, dl, raw))
      return "";
    JsonDocument b;
    b["protected"] = b64url(std::string(prot.c_str())).c_str();
    b["payload"] = b64url(std::string(payload.c_str())).c_str();
    b["signature"] = b64url(raw, 64).c_str();
    String out;
    serializeJson(b, out);
    return out;
  }

  // A signed POST; payload "" is POST-as-GET. Retries once on a stale nonce.
  Resp post(const String& url, const String& payload, bool useJwk = false) {
    Resp r;
    for (int attempt = 0; attempt < 3; attempt++) {
      if (!nonce.length()) {
        Resp n = request("HEAD", newNonceUrl);
        nonce = n.nonce;
        if (!nonce.length()) {
          r.body = "no nonce";
          return r;
        }
      }
      String body = sign(url, payload, useJwk);
      if (!body.length()) {
        r.body = "signing failed";
        return r;
      }
      nonce = "";
      r = request("POST", url, body, "application/jose+json");
      nonce = r.nonce;
      if (!(r.code == 400 && r.body.indexOf("badNonce") >= 0)) return r;
    }
    return r;
  }

  bool account(const String& email, String& err) {
    JsonDocument p;
    p["termsOfServiceAgreed"] = true;
    if (email.length()) p["contact"][0] = "mailto:" + email;
    String body;
    serializeJson(p, body);
    Resp r = post(newAccountUrl, body, true);
    if ((r.code != 200 && r.code != 201) || !r.location.length()) {
      err = "Let's Encrypt account: " + why(r);
      return false;
    }
    kid = r.location;
    return true;
  }
};

// ------------------------------------------------------------------ challenge record writers
static const char* CF_API = "https://api.cloudflare.com/client/v4";

static Resp cf(const Cfg& c, const char* method, const String& path, const String& body = "") {
  return request(method, String(CF_API) + path, body, body.length() ? "application/json" : nullptr,
                 {{"Authorization", "Bearer " + c.cfToken}});
}

static bool cfZone(const Cfg& c, const String& name, String& zoneId, String& zoneName, String& err) {
  for (auto& cand : shantyman::zoneCandidates(name.c_str())) {
    Resp r = cf(c, "GET", String("/zones?name=") + cand.c_str());
    JsonDocument d;
    if (r.code == 200 && !deserializeJson(d, r.body) && d["result"][0]["id"].is<const char*>()) {
      zoneId = d["result"][0]["id"].as<const char*>();
      zoneName = cand.c_str();
      return true;
    }
    if (r.code == 401 || r.code == 403) {
      err = "Cloudflare refused the token (" + why(r) + ").";
      return false;
    }
  }
  err = "The token can't see a Cloudflare zone for " + name + ". Give it Zone → DNS → Edit on that domain.";
  return false;
}

static String cfWriteName(const Cfg& c) { return c.writeName.length() ? c.writeName : String(shantyman::challengeName(c.domain.c_str()).c_str()); }

struct Written {
  String zone, id;
};

static void cfRemoveTxt(const Cfg& c, const String& zone, const String& name) {
  Resp r = cf(c, "GET", "/zones/" + zone + "/dns_records?type=TXT&name=" + name);
  JsonDocument d;
  if (r.code != 200 || deserializeJson(d, r.body)) return;
  for (JsonVariant rec : d["result"].as<JsonArray>()) cf(c, "DELETE", "/zones/" + zone + "/dns_records/" + (rec["id"] | ""));
}

static bool writeTxt(const Cfg& c, const String& value, Written& w, String& err) {
  if (c.provider == "shantyman") {  // the voice service writes it, for this radio's own name only
    JsonDocument b, r;
    b["value"] = value;
    if (!cloud::radioCall("dns-txt", b, r, err)) return false;
    w.zone = "shantyman";
    return true;
  }
  if (c.provider == "acmedns") {
    if (!c.adUser.length() || !c.adKey.length() || !c.adSub.length()) {
      err = "Register with acme-dns first.";
      return false;
    }
    JsonDocument b;
    b["subdomain"] = c.adSub;
    b["txt"] = value;
    String body;
    serializeJson(b, body);
    Resp r = request("POST", c.adServer + "/update", body, "application/json", {{"X-Api-User", c.adUser}, {"X-Api-Key", c.adKey}});
    if (r.code != 200) {
      err = "acme-dns update failed (" + why(r) + ").";
      return false;
    }
    return true;
  }
  String name = cfWriteName(c), zoneName;
  if (!cfZone(c, name, w.zone, zoneName, err)) return false;
  cfRemoveTxt(c, w.zone, name);  // leftovers from an interrupted attempt
  JsonDocument b;
  b["type"] = "TXT";
  b["name"] = name;
  b["content"] = String("\"") + value + "\"";
  b["ttl"] = 60;
  b["comment"] = "Shantyman radio certificate check; removed automatically";
  String body;
  serializeJson(b, body);
  Resp r = cf(c, "POST", "/zones/" + w.zone + "/dns_records", body);
  JsonDocument d;
  if (r.code != 200 || deserializeJson(d, r.body) || !(d["success"] | false)) {
    err = "Cloudflare didn't add the record (" + why(r) + ").";
    return false;
  }
  w.id = d["result"]["id"] | "";
  return true;
}

static void removeTxt(const Cfg& c, const Written& w) {
  if (w.zone == "shantyman") {
    JsonDocument b, r;
    String err;
    cloud::radioCall("dns-untxt", b, r, err);
    return;
  }
  if (c.provider == "cloudflare" && w.zone.length() && w.id.length()) cf(c, "DELETE", "/zones/" + w.zone + "/dns_records/" + w.id);
}

// Wait until public DNS shows the value (follows CNAMEs), so Let's Encrypt sees it too.
static bool visible(const String& name, const String& value, uint32_t waitMs) {
  uint32_t t0 = millis();
  do {
    Resp r = request("GET", "https://cloudflare-dns.com/dns-query?type=TXT&name=" + name, "", nullptr, {{"Accept", "application/dns-json"}});
    if (r.code == 200 && r.body.indexOf(value) >= 0) return true;
    vTaskDelay(pdMS_TO_TICKS(5000));
  } while (millis() - t0 < waitMs);
  return false;
}

// ------------------------------------------------------------------ one attempt
static bool csr(const String& domain, mbedtls_pk_context& key, Rng& rng, std::string& der, String& err) {
  mbedtls_x509write_csr w;
  mbedtls_x509write_csr_init(&w);
  mbedtls_x509write_csr_set_md_alg(&w, MBEDTLS_MD_SHA256);
  mbedtls_x509write_csr_set_key(&w, &key);
  String subj = "CN=" + domain;
  mbedtls_x509_san_list san{};
  san.node.type = MBEDTLS_X509_SAN_DNS_NAME;
  san.node.san.unstructured_name.p = (unsigned char*)domain.c_str();
  san.node.san.unstructured_name.len = domain.length();
  Scratch buf(1024);
  int n = -1;
  if (buf.ok() && !mbedtls_x509write_csr_set_subject_name(&w, subj.c_str()) && !mbedtls_x509write_csr_set_subject_alternative_name(&w, &san))
    n = mbedtls_x509write_csr_der(&w, buf.data(), buf.size(), mbedtls_ctr_drbg_random, &rng.drbg);
  mbedtls_x509write_csr_free(&w);
  if (n <= 0) {
    err = "Couldn't make the certificate request.";
    return false;
  }
  der.assign(buf.chars() + buf.size() - n, n);  // mbedTLS writes DER at the end of the buffer
  return true;
}

static bool attempt(String& err) {
  Cfg c;
  {
    Lock l;
    c = cfg;
  }
  if (time(nullptr) < 1700000000) {
    err = "The clock isn't set yet (no internet time).";
    return false;
  }
  if (!shantyman::validCertDomain(c.domain.c_str())) {
    err = "Set the name first, e.g. music.yourdomain.com.";
    return false;
  }
  Acme a;
  setStep("Contacting Let's Encrypt");
  if (!a.directory(c.staging ? LE_STAGING : LE_PROD, err)) return false;
  if (!a.acct.load(a.rng, err) || !a.account(c.email, err)) return false;

  setStep("Asking for a certificate for " + c.domain);
  JsonDocument o;
  o["identifiers"][0]["type"] = "dns";
  o["identifiers"][0]["value"] = c.domain;
  String ob;
  serializeJson(o, ob);
  Resp r = a.post(a.newOrderUrl, ob);
  JsonDocument order;
  if (r.code != 201 || deserializeJson(order, r.body)) {
    err = "New order: " + why(r);
    return false;
  }
  String orderUrl = r.location, finalizeUrl = order["finalize"] | "";
  std::string thumb = shantyman::jwkThumbprint(a.acct.x, a.acct.y);

  for (JsonVariant az : order["authorizations"].as<JsonArray>()) {
    String azUrl = az.as<const char*>();
    Resp ar = a.post(azUrl, "");
    JsonDocument auth;
    if (ar.code != 200 || deserializeJson(auth, ar.body)) {
      err = "Authorization: " + why(ar);
      return false;
    }
    if (String(auth["status"] | "") == "valid") continue;  // proved recently; nothing to do
    String token, chUrl;
    for (JsonVariant ch : auth["challenges"].as<JsonArray>())
      if (String(ch["type"] | "") == "dns-01") {
        token = ch["token"] | "";
        chUrl = ch["url"] | "";
      }
    if (!token.length()) {
      err = "Let's Encrypt offered no DNS check.";
      return false;
    }
    String value = shantyman::dns01Value(token.c_str(), thumb).c_str();
    setStep(c.provider == "acmedns" ? "Writing the check record to acme-dns"
            : c.provider == "shantyman" ? "Asking the Shantyman service to write the check record"
                                        : "Writing the check record in Cloudflare");
    Written w;
    if (!writeTxt(c, value, w, err)) return false;
    setStep("Waiting for DNS to show the check record");
    String lookName = shantyman::challengeName(c.domain.c_str()).c_str();
    if (!visible(lookName, value, 120000))
      log_w("acme: %s not visible yet; asking anyway", lookName.c_str());
    vTaskDelay(pdMS_TO_TICKS(5000));
    setStep("Let's Encrypt is checking the record");
    a.post(chUrl, "{}");
    String status = "pending", detail;
    for (int i = 0; i < 40 && (status == "pending" || status == "processing"); i++) {
      vTaskDelay(pdMS_TO_TICKS(3000));
      Resp pr = a.post(azUrl, "");
      JsonDocument pd;
      if (pr.code == 200 && !deserializeJson(pd, pr.body)) {
        status = pd["status"] | "pending";
        for (JsonVariant ch : pd["challenges"].as<JsonArray>())
          if (ch["error"]["detail"].is<const char*>()) detail = ch["error"]["detail"].as<const char*>();
      }
    }
    removeTxt(c, w);
    if (status != "valid") {
      err = "The DNS check didn't pass" + (detail.length() ? ": " + detail : String(" (") + status + ")") +
            (c.provider == "acmedns" ? ". Is the CNAME in place?" : ".");
      return false;
    }
  }

  setStep("Making the key and the certificate request");
  mbedtls_pk_context key;
  mbedtls_pk_init(&key);
  std::string der;
  bool ok = newKey(key, a.rng) && csr(c.domain, key, a.rng, der, err);
  String keyPem = ok ? keyToPem(key) : "";
  mbedtls_pk_free(&key);
  if (!ok || !keyPem.length()) {
    if (!err.length()) err = "Couldn't make a key.";
    return false;
  }
  JsonDocument f;
  f["csr"] = b64url(der).c_str();
  String fb;
  serializeJson(f, fb);
  r = a.post(finalizeUrl, fb);
  if (r.code != 200) {
    err = "Finalize: " + why(r);
    return false;
  }
  setStep("Waiting for the certificate");
  String certUrl;
  for (int i = 0; i < 30 && !certUrl.length(); i++) {
    JsonDocument od;
    if (!deserializeJson(od, r.body)) {
      String st = od["status"] | "";
      if (st == "valid") certUrl = od["certificate"] | "";
      else if (st == "invalid") {
        err = "Let's Encrypt refused the order.";
        return false;
      }
    }
    if (certUrl.length()) break;
    vTaskDelay(pdMS_TO_TICKS(2000));
    r = a.post(orderUrl, "");
  }
  if (!certUrl.length()) {
    err = "The certificate didn't come in time.";
    return false;
  }
  r = a.post(certUrl, "");
  if (r.code != 200 || r.body.indexOf("BEGIN CERTIFICATE") < 0) {
    err = "Download: " + why(r);
    return false;
  }
  setStep("Installing the certificate");
  if (!tls::install(r.body, keyPem, err)) return false;
  {
    Lock l;
    cfg.issued = c.domain;
  }
  secure::reloadCertificate();
  return true;
}

static void run(bool forced) {
  bool due;
  String domain;
  {
    Lock l;
    domain = cfg.domain;
    due = forced || shantyman::renewDue(cfg.issued == cfg.domain && !tls::selfSigned() && tls::daysLeft() > -9999, tls::daysLeft());
  }
  time_t now = time(nullptr);
  if (!due) {
    Lock l;
    nextAt = now + 24 * 3600;
    step = "";
    return;
  }
  working = true;
  lastTry = now;
  String err;
  bool ok = attempt(err);
  {
    Lock l;
    if (ok) {
      failures = 0;
      lastOk = time(nullptr);
      lastError = "";
      step = "";
      nextAt = lastOk + 24 * 3600;
    } else {
      failures++;
      lastError = err;
      step = "";
      nextAt = time(nullptr) + shantyman::retryHours(failures) * 3600;
      log_w("acme: %s", err.c_str());
    }
    save();
  }
  working = false;
}

// A renewal runs in a task made for it (mem::OnDemand): 16 kB of stack, held only while it works.
static void work() {
  bool on;
  {
    Lock l;
    on = cfg.on;
  }
  bool forced = wantNow;
  wantNow = false;
  if (on || forced) run(forced);
}
static mem::OnDemand job("acme", 16384, work);

// Every 30 s (the first a minute after start, to let the radio settle): is one due, or asked for?
static void checkTimer(TimerHandle_t t) {
  xTimerChangePeriod(t, pdMS_TO_TICKS(30000), 0);
  if (job.busy() || xSemaphoreTake(lock(), 0) != pdTRUE) return;  // working, or busy: next time
  bool on = cfg.on;
  time_t next = nextAt;
  xSemaphoreGive(lock());
  time_t now = time(nullptr);
  if (wantNow || (on && now > 1700000000 && now >= next)) job.kick();
}

// ------------------------------------------------------------------ public
void begin() {
  static bool started = false;
  if (started) return;
  started = true;
  load();
  TimerHandle_t t = xTimerCreate("acme", pdMS_TO_TICKS(60000), pdTRUE, nullptr, checkTimer);
  mem::mustStart(t && xTimerStart(t, 0) == pdPASS, "certificates (timer)");
}

void renewNow() { wantNow = true; }

// The voice service gave this radio its own name (<radio id>.r.shantyman.dev): use it, unless an
// admin set up a certificate for their own domain (that stays theirs).
void useServiceName(const String& name) {
  if (!shantyman::validCertDomain(name.c_str())) return;
  Lock l;
  if (cfg.domain.length() && cfg.provider != "shantyman") return;
  if (cfg.domain == name && cfg.on) return;
  if (cfg.domain != name) cfg.issued = "";
  cfg.domain = name;
  cfg.provider = "shantyman";
  cfg.on = true;
  nextAt = 0;  // get the certificate soon
  save();
  log_event("acme: this radio's own name is %s", name.c_str());
}
String issuedFor() {
  Lock l;
  return !tls::selfSigned() && cfg.issued.length() ? cfg.issued : String();
}

void forget() {
  Lock l;
  cfg.issued = "";
  save();
}

String statusJson() {
  Lock l;
  JsonDocument d;
  d["on"] = cfg.on;
  d["domain"] = cfg.domain;
  d["email"] = cfg.email;
  d["provider"] = cfg.provider;
  d["staging"] = cfg.staging;
  d["challenge"] = shantyman::challengeName(cfg.domain.c_str()).c_str();
  d["writeName"] = cfg.writeName;
  d["cfTokenSet"] = cfg.cfToken.length() > 0;
  d["acmeDns"]["server"] = cfg.adServer;
  d["acmeDns"]["registered"] = cfg.adUser.length() > 0;
  d["acmeDns"]["fulldomain"] = cfg.adFull;
  d["working"] = (bool)working;
  d["step"] = step;
  d["error"] = lastError;
  d["lastOk"] = (uint32_t)lastOk;
  d["lastTry"] = (uint32_t)lastTry;
  d["next"] = (uint32_t)nextAt;
  d["issued"] = cfg.issued;
  d["daysLeft"] = tls::daysLeft();
  String out;
  serializeJson(d, out);
  return out;
}

bool configure(JsonVariantConst d, String& err) {
  Lock l;
  Cfg n = cfg;
  if (d["domain"].is<const char*>()) {
    n.domain = d["domain"].as<const char*>();
    n.domain.trim();
    n.domain.toLowerCase();
  }
  if (d["email"].is<const char*>()) n.email = d["email"].as<const char*>();
  if (d["provider"].is<const char*>()) {
    String p = d["provider"].as<const char*>();
    n.provider = p == "acmedns" || p == "shantyman" ? p : "cloudflare";
  }
  if (d["staging"].is<bool>()) n.staging = d["staging"];
  if (d["writeName"].is<const char*>()) {
    n.writeName = d["writeName"].as<const char*>();
    n.writeName.trim();
  }
  if (d["cfToken"].is<const char*>() && strlen(d["cfToken"].as<const char*>()) > 0) n.cfToken = d["cfToken"].as<const char*>();
  if (d["clearToken"] | false) n.cfToken = "";
  if (d["acmeDnsServer"].is<const char*>()) {
    n.adServer = d["acmeDnsServer"].as<const char*>();
    while (n.adServer.endsWith("/")) n.adServer.remove(n.adServer.length() - 1);
    if (!n.adServer.startsWith("https://")) {  // its login can change the radio's DNS record: never in the clear
      err = "The acme-dns server must be an https:// address.";
      return false;
    }
  }
  if (d["on"].is<bool>()) n.on = d["on"];
  if (n.domain.length() && !shantyman::validCertDomain(n.domain.c_str())) {
    err = "That name won't work — use a name on your own domain, like music.yourdomain.com.";
    return false;
  }
  if (n.writeName.length() && !shantyman::validCertDomain(n.writeName.c_str())) {
    err = "The \"write to\" name isn't a valid DNS name.";
    return false;
  }
  if (n.on && !n.domain.length()) {
    err = "Set the name first.";
    return false;
  }
  if (n.domain != cfg.domain) n.issued = "";  // a new name: get a certificate for it
  cfg = n;
  nextAt = 0;  // check soon
  save();
  return true;
}

bool registerAcmeDns(const String& server, String& out, String& err) {
  String srv = server;
  if (!srv.length()) {
    Lock l;
    srv = cfg.adServer;
  }
  while (srv.endsWith("/")) srv.remove(srv.length() - 1);
  if (!srv.startsWith("https://")) {
    err = "The acme-dns server must be an https:// address.";
    return false;
  }
  Resp r = request("POST", srv + "/register", "{}", "application/json");
  JsonDocument d;
  if (r.code != 201 || deserializeJson(d, r.body) || !d["username"].is<const char*>()) {
    err = "acme-dns registration failed (" + why(r) + ").";
    return false;
  }
  Lock l;
  cfg.adServer = srv;
  cfg.adUser = d["username"] | "";
  cfg.adKey = d["password"] | "";
  cfg.adSub = d["subdomain"] | "";
  cfg.adFull = d["fulldomain"] | "";
  cfg.provider = "acmedns";
  save();
  JsonDocument o;
  o["fulldomain"] = cfg.adFull;
  o["cname"] = shantyman::challengeName(cfg.domain.length() ? cfg.domain.c_str() : "music.yourdomain.com").c_str();
  serializeJson(o, out);
  return true;
}

bool test(String& msg) {
  Cfg c;
  {
    Lock l;
    c = cfg;
  }
  if (!shantyman::validCertDomain(c.domain.c_str())) {
    msg = "Set the name first.";
    return false;
  }
  String look = shantyman::challengeName(c.domain.c_str()).c_str();
  if (c.provider == "acmedns") {
    if (!c.adFull.length()) {
      msg = "Register with acme-dns first.";
      return false;
    }
    Resp r = request("GET", "https://cloudflare-dns.com/dns-query?type=CNAME&name=" + look, "", nullptr, {{"Accept", "application/dns-json"}});
    if (r.code == 200 && r.body.indexOf(c.adFull) >= 0) {
      msg = "Ready: " + look + " points to acme-dns.";
      return true;
    }
    msg = "Add a CNAME in Cloudflare (DNS only): " + look + " → " + c.adFull + ". It can take a few minutes to show.";
    return false;
  }
  if (!c.cfToken.length()) {
    msg = "Paste a Cloudflare API token first.";
    return false;
  }
  String id, zone, err, write = c.writeName.length() ? c.writeName : look;
  if (!cfZone(c, write, id, zone, err)) {
    msg = err;
    return false;
  }
  msg = "Ready: the token can write " + write + " in the " + zone + " zone.";
  if (c.writeName.length()) msg += " Make sure " + look + " is a CNAME to " + c.writeName + ".";
  return true;
}

// A backup is data: the same checks as configure(), so a restored file can't point the radio's
// DNS logins at a plain-http server or put odd characters into the Cloudflare URLs.
void importJson(JsonVariantConst d) {
  Cfg n;
  n.on = d["on"] | false;
  n.staging = d["staging"] | false;
  n.domain = d["domain"] | "";
  n.email = d["email"] | "";
  n.provider = d["provider"] | "cloudflare";
  n.cfToken = d["cfToken"] | "";
  n.writeName = d["writeName"] | "";
  n.adServer = d["adServer"] | "https://auth.acme-dns.io";
  n.adUser = d["adUser"] | "";
  n.adKey = d["adKey"] | "";
  n.adSub = d["adSub"] | "";
  n.adFull = d["adFull"] | "";
  n.issued = d["issued"] | "";
  if (n.provider != "cloudflare" && n.provider != "acmedns" && n.provider != "shantyman") n.provider = "cloudflare";
  if (!n.adServer.startsWith("https://")) n.adServer = "https://auth.acme-dns.io";
  if (n.domain.length() && !shantyman::validCertDomain(n.domain.c_str())) n.domain = "", n.on = false;
  if (n.writeName.length() && !shantyman::validCertDomain(n.writeName.c_str())) n.writeName = "";
  if (n.issued.length() && !shantyman::validCertDomain(n.issued.c_str())) n.issued = "";
  if (!n.domain.length()) n.on = false;
  Lock l;
  cfg = n;
  nextAt = 0;
  save();
}

void addAlerts(JsonArray out) {
  Lock l;
  int days = tls::daysLeft();
  if (cfg.on && lastError.length() && failures >= 2) {
    JsonObject a = out.add<JsonObject>();
    a["id"] = "cert";
    a["text"] = "The certificate didn't renew: " + lastError;
  } else if (!tls::selfSigned() && days > -9999 && days < 14) {
    JsonObject a = out.add<JsonObject>();
    a["id"] = "cert";
    a["text"] = days < 0 ? String("The HTTPS certificate has expired.") : "The HTTPS certificate expires in " + String(days) + " days.";
  }
}

}  // namespace acme
