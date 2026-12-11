#pragma once
// The hub's HTTPS certificate: a real one uploaded or pushed by an admin (e.g. Let's Encrypt for a
// name on your domain), or a self-signed one made on first boot. Kept in LittleFS under /tls.
#include <Arduino.h>

#include <string>

namespace tls {

// Loads the certificate, making a self-signed one (EC P-256, valid 10 years, for <host>.local,
// <host> and the IP) if there is none. False only if that fails.
bool ensure(const String& host, const String& ip);
String certPem();  // copies: the certificate can be replaced from another task at any time
String keyPem();

// Replace with an uploaded certificate (PEM chain) and key. Checks they parse and match.
// On success the server must be restarted to use it. err says why it was refused.
bool install(const String& certChain, const String& key, String& err);
// The same checks without installing (a restored backup's certificate).
bool check(const String& certChain, const String& key, String& err);
bool removeUploaded();  // back to a fresh self-signed certificate on the next ensure()

// For the admin page: who it's for, who issued it, when it expires, self-signed or not.
String infoJson();
// Days until the certificate expires (negative once it has); -9999 if there is none.
int daysLeft();
bool selfSigned();
// The radio's own certificate authority (DER), for phones to install so they trust the radio's
// certificates. Empty while the radio uses an uploaded certificate, or before it has made one.
std::string caDer();

}  // namespace tls
