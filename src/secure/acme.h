#pragma once
// Automatic HTTPS certificates from Let's Encrypt (ACME, RFC 8555) for a name on your own
// domain, e.g. music.example.com, renewed by the radio itself about 30 days before expiry.
//
// The radio proves it controls the name with a DNS-01 challenge, so nothing on the internet ever
// connects to it (port 443 stays local). Two ways to write the challenge record:
//   - Cloudflare: an API token (Zone → DNS → Edit, limited to one zone, ideally locked to your
//     home IP). Optional "write to" name for a CNAME to a second domain, so the token never
//     touches your main zone.
//   - acme-dns: a CNAME from _acme-challenge.<name> to an acme-dns subdomain (the public
//     auth.acme-dns.io or your own); the radio's acme-dns login can change only that one record.
#include <Arduino.h>
#include <ArduinoJson.h>

namespace acme {

void begin();                     // background task: daily check, renews when due
String statusJson();              // settings (secrets only as "set") and progress, for admins
bool configure(JsonVariantConst d, String& err);
void renewNow();                  // start an attempt now (also when not yet due)
void useServiceName(const String& name);  // the voice service's name for this radio (unless an admin set their own)
String issuedFor();               // the name the installed Let's Encrypt certificate is for ("" if none)
bool registerAcmeDns(const String& server, String& resultJson, String& err);
bool test(String& message);       // checks the token / acme-dns login and the CNAME
void forget();                    // a certificate was uploaded or removed by hand
void exportJson(JsonObject out);  // settings with secrets, for the backup file
void importJson(JsonVariantConst in);
void addAlerts(JsonArray out);    // renewal failing, or the certificate close to expiring

}  // namespace acme
