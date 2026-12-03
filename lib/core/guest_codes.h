// Guest QR codes: the rules, with no Arduino or storage in them (host-tested; src/guest_links.cpp
// keeps the list in flash and hands it the time).
//
// A new code each time a screen shows the QR, good for `hours` from when it was issued (0 = no end).
// Before the radio knows the date a code is stamped with the seconds since start-up instead, and gets
// a real date once the clock is set. Times are epoch seconds; `t` = 0 means the clock isn't known.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace shantyman {

struct GuestCode {
  std::string id, key, by;
  uint32_t issued = 0;  // epoch seconds; 0 = before the clock (see up)
  uint32_t up = 0;      // seconds since start-up when issued (only while issued is 0)
};

class GuestCodes {
 public:
  static constexpr size_t MAX = 50;
  std::vector<GuestCode> list;

  // Does this code still work? (t: now, 0 if unknown; up: seconds since start-up)
  static bool live(const GuestCode& c, uint32_t t, uint32_t up, uint32_t hours);
  // When it stops working (epoch), or 0: no end (permanent) or not known yet (no date).
  static uint32_t expires(const GuestCode& c, uint32_t hours);
  // Seconds left for an undated code (meaningless for permanent ones).
  static uint32_t left(const GuestCode& c, uint32_t up, uint32_t hours);

  // Give undated codes their real issue time once the clock is known. True if any changed.
  bool date(uint32_t t, uint32_t up);
  // A code for a screen: a new one, or with hours = 0 the newest one again (the QR stays the same).
  // At MAX the oldest is dropped (its id added to *dropped, so its guests can be signed out).
  // id and key come from the caller (random).
  const GuestCode& issue(const std::string& id, const std::string& key, const std::string& by,
                         uint32_t t, uint32_t up, uint32_t hours, std::vector<std::string>* dropped = nullptr);
  // The id of the live code with this key, or "" (constant-time comparison per code).
  std::string match(const std::string& key, uint32_t t, uint32_t up, uint32_t hours) const;
  const GuestCode* find(const std::string& id) const;
  bool remove(const std::string& id);
  std::vector<std::string> clear();  // every id
  // Drop the codes that have run out; returns their ids (their guests are signed out).
  std::vector<std::string> prune(uint32_t t, uint32_t up, uint32_t hours);
};

}  // namespace shantyman
