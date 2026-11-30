#pragma once
// Subnets to search for the WiiM when it isn't on ours (another VLAN the radio can reach).
// "192.168.20.0/24, 10.0.30.15" -> list of {network, prefix}. A bare address is /32.
// Searches are capped at /22 (1022 hosts) so a typo can't start a 65 000-host sweep.
#include <stdint.h>

#include <string>
#include <vector>

namespace shantyman {

struct Subnet {
  uint32_t net = 0;  // host byte order, already masked
  int prefix = 32;
  uint32_t first() const;  // first usable host (the address itself for /31 and /32)
  uint32_t last() const;
  uint32_t size() const { return last() - first() + 1; }
};

constexpr int MIN_SWEEP_PREFIX = 22;

bool parseIPv4(const std::string& s, uint32_t& out);
std::string formatIPv4(uint32_t ip);
// Returns false if any entry is malformed or wider than /22 (nothing is added then).
bool parseSubnets(const std::string& text, std::vector<Subnet>& out);
// Our own subnet from address + mask, narrowed to the /24 around us if it's wider than /22.
Subnet ownSubnet(uint32_t ip, uint32_t mask);

}  // namespace shantyman
