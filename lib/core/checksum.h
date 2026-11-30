#pragma once
// Reading published SHA-256 checksums: GitHub's asset digest ("sha256:<hex>") or a .sha256 file
// ("<hex>  firmware.bin", as sha256sum writes it).
#include <cstddef>
#include <cstdint>
#include <string>

namespace shantyman {

// The first 64-hex-digit run in text (after an optional "sha256:"), as 32 bytes. False if none.
bool parseSha256(const std::string& text, uint8_t out[32]);
std::string hex32(const uint8_t h[32]);

}  // namespace shantyman
