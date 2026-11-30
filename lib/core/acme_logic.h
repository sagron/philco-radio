#pragma once
// Pure pieces of the ACME (Let's Encrypt) client, host-tested: base64url, SHA-256, the account
// key's JWK and thumbprint, ECDSA signature conversion, DNS-01 names and values, and when to renew.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace shantyman {

std::string b64url(const uint8_t* data, size_t len);
inline std::string b64url(const std::string& s) { return b64url((const uint8_t*)s.data(), s.size()); }

void sha256(const uint8_t* data, size_t len, uint8_t out[32]);
std::string sha256Raw(const std::string& s);  // 32 raw bytes

// The account key as a JWK (RFC 7517), members in the order RFC 7638 requires for the thumbprint.
std::string ecJwk(const uint8_t x[32], const uint8_t y[32]);
std::string jwkThumbprint(const uint8_t x[32], const uint8_t y[32]);  // base64url(SHA-256(JWK))

// ECDSA signatures come out of mbedTLS as DER (SEQUENCE of two INTEGERs); JWS ES256 wants the
// two 32-byte numbers back to back. False if the DER doesn't parse.
bool derSigToRaw(const uint8_t* der, size_t len, uint8_t out[64]);

// DNS-01: the TXT value is base64url(SHA-256(token "." thumbprint)), always 43 characters.
std::string dns01Value(const std::string& token, const std::string& thumbprint);
// The record Let's Encrypt looks up; "override" is the name to write instead when that record
// is a CNAME to somewhere else (a second domain, or an acme-dns name).
std::string challengeName(const std::string& domain);
// "a.b.example.com" → {"a.b.example.com", "b.example.com", "example.com"}: where to look for
// the Cloudflare zone a record belongs to.
std::vector<std::string> zoneCandidates(const std::string& name);

// A host name we can get a certificate for: letters, digits, dashes and dots, 2+ labels,
// no wildcard, no ".local".
bool validCertDomain(const std::string& d);

// Renew when the certificate isn't ours for this domain yet, or within 30 days of expiry.
bool renewDue(bool haveCertForDomain, int daysLeft);
// After a failed attempt: 1 h, then 4 h, then daily.
uint32_t retryHours(int failures);

}  // namespace shantyman
