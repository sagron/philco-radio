#pragma once
// Line protocol between the cabinet controller (ESP32-S3) and the home hub (ESP32-P4), over a
// wired UART: one JSON object per line, followed by '*' and a CRC-8 in two hex digits.
//
//   {"t":"state","d":{...}}*5c\n
//
// Compact JSON never contains a raw newline, so lines can't be confused; a bad CRC drops the
// line (the next state push corrects anything missed). Message types:
//   hub → S3:  hello {v}, cmd {r: role, c: {command}}, req {id, r, m, p, ct?, b?}
//   S3 → hub:  cfg {ssid, pass, host, v}, state {d}, music {d}, res {id, s, ct, b}
#include <stdint.h>

#include <string>

namespace philco {

uint8_t crc8(const char* data, size_t len);  // polynomial 0x07, init 0

// "<json>*<crc>\n"
std::string linkEncode(const std::string& json);
// Checks and strips the CRC (the line may or may not end in \r or \n). False if it doesn't match.
bool linkDecode(const std::string& line, std::string& json);

// Roles carried with every command and request from the hub.
enum class Role : uint8_t { Guest = 0, Member = 1, Admin = 2 };
const char* roleName(Role r);
bool roleFromName(const char* s, Role& out);

// Which commands each role may send (admin: all). Guests get the everyday controls only;
// members everything except network, guest-access, firmware and restart settings.
bool commandAllowed(Role r, const char* cmd);
// Which /api paths a proxied request may reach (method in upper case).
bool requestAllowed(Role r, const char* method, const char* path);

}  // namespace philco
