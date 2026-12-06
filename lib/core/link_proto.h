#pragma once
// Roles and what each may do (commandAllowed, requestAllowed), used by the web server and the
// HTTPS front end. linkEncode/linkDecode are a CRC-checked line format left from an earlier
// two-board design; the firmware doesn't use them (only the host tests do).
#include <stdint.h>

#include <string>

namespace shantyman {

uint8_t crc8(const char* data, size_t len);  // polynomial 0x07, init 0

// "<json>*<crc>\n"
std::string linkEncode(const std::string& json);
// Checks and strips the CRC (the line may or may not end in \r or \n). False if it doesn't match.
bool linkDecode(const std::string& line, std::string& json);

// Roles carried with every command and request.
// Kid: a signed-in account's profile marked for kids (Manage profiles). Only an account is an admin
// or member; a screen on a kids profile acts as Kid whatever its account is.
enum class Role : uint8_t { Guest = 0, Member = 1, Admin = 2, Kid = 3 };
const char* roleName(Role r);
bool roleFromName(const char* s, Role& out);

// Which commands each role may send (admin: all). Guests get the everyday controls only;
// members everything except network, guest-access, firmware and restart settings.
bool commandAllowed(Role r, const char* cmd);
// Which /api paths a proxied request may reach (method in upper case).
bool requestAllowed(Role r, const char* method, const char* path);

// Admin actions that can lock people out, change who reaches the radio or run code on every
// screen: the admin confirms their password first, even when signed in (the HTTPS front end keeps
// the confirmation for 10 minutes). Commands from the app's live connection, and /api requests.
bool commandNeedsConfirm(const char* cmd);
bool requestNeedsConfirm(const char* method, const char* path);

}  // namespace shantyman
