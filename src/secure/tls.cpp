#define MBEDTLS_ALLOW_PRIVATE_ACCESS  // certificate fields (subject, dates) for the info page
#include "tls.h"
#include "../logbuf.h"
#include "../mem.h"
#include "../settings.h"

#include <ArduinoJson.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/ecp.h>
#include <mbedtls/entropy.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/x509_csr.h>
#include <time.h>

#include <mutex>

namespace tls {

// Set by the certificate task (renewals), the HTTPS task (uploads), a restore and restartTask, and
// read by all of those and the main loop: under tlsMu, and handed out as copies.
static String cert, key;
static std::recursive_mutex tlsMu;
String certPem() {
  std::lock_guard<std::recursive_mutex> l(tlsMu);
  return cert;
}
String keyPem() {
  std::lock_guard<std::recursive_mutex> l(tlsMu);
  return key;
}

static bool writeFile(const char* p, const String& s) {
  return settings::saveFile(p, s);  // settings: callers of writeFile()
}

// A copy of the certificate, key and self-signed note in NVS: uploading the web files over USB
// rewrites the whole file system, and a new certificate each time means every browser has to
// accept the radio again. ensure() puts the files back from here when they've gone.
static String keptCopy(Preferences& p, const char* k) {
  size_t n = p.getBytesLength(k);
  String out;
  if (!n) return out;
  Scratch b(n + 1);
  if (!b.ok()) return out;
  p.getBytes(k, b.data(), n);
  b.data()[n] = 0;
  out = b.chars();
  return out;
}
static void keepCopy(const String& c, const String& k, const String& self) {  // caller holds tlsMu
  Preferences p;
  if (!p.begin("tls", false)) return;
  if (keptCopy(p, "cert") == c && keptCopy(p, "key") == k && keptCopy(p, "self") == self) {
    p.end();
    return;
  }
  p.clear();
  bool ok = !c.length() || (p.putBytes("cert", c.c_str(), c.length()) == c.length() &&
                            p.putBytes("key", k.c_str(), k.length()) == k.length() &&
                            (!self.length() || p.putBytes("self", self.c_str(), self.length()) == self.length()));
  if (!ok) {
    p.clear();  // half a copy is worse than none
    log_w("tls: no room to keep a copy of the certificate (a USB upload of the web files will make a new one)");
  }
  p.end();
}

static bool makeSelfSigned(const String& host, const String& ip) {  // caller holds tlsMu
  Scratch buf(4096);
  if (!buf.ok()) return false;
  mbedtls_pk_context pk;
  mbedtls_entropy_context ent;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_x509write_cert crt;
  mbedtls_pk_init(&pk);
  mbedtls_entropy_init(&ent);
  mbedtls_ctr_drbg_init(&drbg);
  mbedtls_x509write_crt_init(&crt);
  bool ok = false;
  do {
    const char* pers = "shantyman-hub";
    if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, (const unsigned char*)pers, strlen(pers))) break;
    if (mbedtls_pk_setup(&pk, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY))) break;
    if (mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(pk), mbedtls_ctr_drbg_random, &drbg)) break;
    String subject = "CN=" + host + ".local,O=Shantyman radio";
    mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt, &pk);
    mbedtls_x509write_crt_set_issuer_key(&crt, &pk);
    if (mbedtls_x509write_crt_set_subject_name(&crt, subject.c_str())) break;
    if (mbedtls_x509write_crt_set_issuer_name(&crt, subject.c_str())) break;
    unsigned char serial[8];
    mbedtls_ctr_drbg_random(&drbg, serial, sizeof serial);
    serial[0] &= 0x7f;
    if (mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof serial)) break;
    if (mbedtls_x509write_crt_set_validity(&crt, "20260101000000", "20360101000000")) break;
    mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1);
    // Names the certificate is for: <host>.local, <host>, and the IP.
    String dns1 = host + ".local", dns2 = host;
    mbedtls_x509_san_list n1{}, n2{}, n3{};
    n1.node.type = MBEDTLS_X509_SAN_DNS_NAME;
    n1.node.san.unstructured_name.p = (unsigned char*)dns1.c_str();
    n1.node.san.unstructured_name.len = dns1.length();
    n1.next = &n2;
    n2.node.type = MBEDTLS_X509_SAN_DNS_NAME;
    n2.node.san.unstructured_name.p = (unsigned char*)dns2.c_str();
    n2.node.san.unstructured_name.len = dns2.length();
    IPAddress a;
    unsigned char ipb[4];
    if (a.fromString(ip)) {
      for (int i = 0; i < 4; i++) ipb[i] = a[i];
      n3.node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
      n3.node.san.unstructured_name.p = ipb;
      n3.node.san.unstructured_name.len = 4;
      n2.next = &n3;
    }
    if (mbedtls_x509write_crt_set_subject_alternative_name(&crt, &n1)) break;
    memset(buf.data(), 0, buf.size());
    if (mbedtls_x509write_crt_pem(&crt, buf.data(), buf.size(), mbedtls_ctr_drbg_random, &drbg)) break;
    cert = buf.chars();
    memset(buf.data(), 0, buf.size());
    if (mbedtls_pk_write_key_pem(&pk, buf.data(), buf.size())) break;
    key = buf.chars();
    LittleFS.mkdir("/tls");
    ok = writeFile("/tls/cert.pem", cert) && writeFile("/tls/key.pem", key);
    writeFile("/tls/self", ip + " " + host);  // made for this address and name: a new one of either makes a new one
    if (ok) keepCopy(cert, key, ip + " " + host);
  } while (false);
  mbedtls_x509write_crt_free(&crt);
  mbedtls_pk_free(&pk);
  mbedtls_ctr_drbg_free(&drbg);
  mbedtls_entropy_free(&ent);
  if (ok) log_event("tls: made a self-signed certificate for %s.local", host.c_str());
  return ok;
}

bool ensure(const String& host, const String& ip) {
  // A certificate that's there but couldn't be read (out of memory) is never replaced: HTTPS waits
  // for the next try rather than lose an uploaded or Let's Encrypt one.
  std::lock_guard<std::recursive_mutex> l(tlsMu);
  String self, c, k;
  if (settings::readText("/tls/cert.pem", c) == settings::Read::Failed ||
      settings::readText("/tls/key.pem", k) == settings::Read::Failed ||
      settings::readText("/tls/self", self) == settings::Read::Failed)
    return false;
  if (!c.length() && !k.length() && !self.length()) {
    // No certificate files (the web files were uploaded over USB): put back the kept copy.
    Preferences p;
    if (p.begin("tls", true)) {
      c = keptCopy(p, "cert");
      k = keptCopy(p, "key");
      self = keptCopy(p, "self");
      p.end();
    }
    if (c.length() && k.length()) {
      LittleFS.mkdir("/tls");
      if (writeFile("/tls/cert.pem", c) && writeFile("/tls/key.pem", k) && (!self.length() || writeFile("/tls/self", self)))
        log_event("tls: certificate files were missing: put back the kept copy");
    }
  } else if (c.length() && k.length()) {
    keepCopy(c, k, self);  // also brings the copy up to date after a restore from a backup
  }
  cert = c;
  key = k;
  // A self-signed certificate names the radio's address; after a new DHCP address make a new one
  // (an uploaded or Let's Encrypt certificate is for a domain name, so it's kept).
  bool stale = self.length() && ip.length() && ip != "0.0.0.0" && self != ip + " " + host;
  if (cert.length() && key.length() && !stale) return true;
  if (stale) log_event("tls: the radio is now %s.local at %s: new self-signed certificate", host.c_str(), ip.c_str());
  return makeSelfSigned(host, ip);
}

// Parses the certificate chain and key and checks they belong together. err says why not.
bool check(const String& chain, const String& k, String& err) {
  mbedtls_x509_crt c;
  mbedtls_pk_context pk;
  mbedtls_x509_crt_init(&c);
  mbedtls_pk_init(&pk);
  mbedtls_entropy_context ent;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_entropy_init(&ent);
  mbedtls_ctr_drbg_init(&drbg);
  mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &ent, nullptr, 0);
  bool ok = false;
  if (mbedtls_x509_crt_parse(&c, (const unsigned char*)chain.c_str(), chain.length() + 1)) err = "The certificate isn't valid PEM.";
  else if (mbedtls_pk_parse_key(&pk, (const unsigned char*)k.c_str(), k.length() + 1, nullptr, 0, mbedtls_ctr_drbg_random, &drbg))
    err = "The private key isn't valid PEM (or is password-protected).";
  else if (mbedtls_pk_check_pair(&c.pk, &pk, mbedtls_ctr_drbg_random, &drbg)) err = "The key doesn't match the certificate.";
  else ok = true;
  mbedtls_x509_crt_free(&c);
  mbedtls_pk_free(&pk);
  mbedtls_ctr_drbg_free(&drbg);
  mbedtls_entropy_free(&ent);
  return ok;
}

bool install(const String& chain, const String& k, String& err) {
  if (!check(chain, k, err)) return false;
  std::lock_guard<std::recursive_mutex> l(tlsMu);
  LittleFS.mkdir("/tls");
  bool ok = writeFile("/tls/cert.pem", chain) && writeFile("/tls/key.pem", k);
  LittleFS.remove("/tls/self");
  if (ok) {
    cert = chain;
    key = k;
    keepCopy(chain, k, "");
  } else err = "Couldn't save it.";
  return ok;
}

bool removeUploaded() {
  std::lock_guard<std::recursive_mutex> l(tlsMu);
  LittleFS.remove("/tls/cert.pem");
  LittleFS.remove("/tls/key.pem");
  LittleFS.remove("/tls/self");
  cert = key = "";
  keepCopy("", "", "");  // or the next start would put it back
  return true;
}

int daysLeft() {
  const String pem = certPem();  // parsed from a copy: a renewal may replace it meanwhile
  mbedtls_x509_crt c;
  mbedtls_x509_crt_init(&c);
  int days = -9999;
  if (!mbedtls_x509_crt_parse(&c, (const unsigned char*)pem.c_str(), pem.length() + 1)) {
    struct tm t = {};
    t.tm_year = c.valid_to.year - 1900;
    t.tm_mon = c.valid_to.mon - 1;
    t.tm_mday = c.valid_to.day;
    t.tm_hour = 12;
    time_t now = time(nullptr);
    if (now > 1700000000) days = (int)((mktime(&t) - now) / 86400);
  }
  mbedtls_x509_crt_free(&c);
  return days;
}

bool selfSigned() { return LittleFS.exists("/tls/self"); }

String infoJson() {
  JsonDocument d;
  d["selfSigned"] = LittleFS.exists("/tls/self");
  const String pem = certPem();
  mbedtls_x509_crt c;
  mbedtls_x509_crt_init(&c);
  if (!mbedtls_x509_crt_parse(&c, (const unsigned char*)pem.c_str(), pem.length() + 1)) {
    char b[256];
    if (mbedtls_x509_dn_gets(b, sizeof b, &c.subject) > 0) d["subject"] = b;
    if (mbedtls_x509_dn_gets(b, sizeof b, &c.issuer) > 0) d["issuer"] = b;
    snprintf(b, sizeof b, "%04d-%02d-%02d", c.valid_to.year, c.valid_to.mon, c.valid_to.day);
    d["expires"] = b;
    snprintf(b, sizeof b, "%04d-%02d-%02d", c.valid_from.year, c.valid_from.mon, c.valid_from.day);
    d["from"] = b;
  }
  mbedtls_x509_crt_free(&c);
  String out;
  serializeJson(d, out);
  return out;
}

}  // namespace tls
