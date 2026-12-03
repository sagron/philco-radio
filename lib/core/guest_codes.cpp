#include "guest_codes.h"

#include "hub_logic.h"

namespace shantyman {

bool GuestCodes::live(const GuestCode& c, uint32_t t, uint32_t up, uint32_t hours) {
  if (!hours) return true;  // permanent (an admin's choice)
  uint32_t life = hours * 3600;
  if (c.issued) return !t || c.issued + life > t;  // dated but the clock's gone (a restart): keep until it's back
  return c.up + life > up;
}

uint32_t GuestCodes::expires(const GuestCode& c, uint32_t hours) {
  return c.issued && hours ? c.issued + hours * 3600 : 0;
}

uint32_t GuestCodes::left(const GuestCode& c, uint32_t up, uint32_t hours) {
  uint32_t end = c.up + hours * 3600;
  return end > up ? end - up : 0;
}

bool GuestCodes::date(uint32_t t, uint32_t up) {
  if (!t) return false;
  bool any = false;
  for (auto& c : list)
    if (!c.issued) {
      c.issued = t - (up >= c.up ? up - c.up : 0);
      c.up = 0;
      any = true;
    }
  return any;
}

const GuestCode& GuestCodes::issue(const std::string& id, const std::string& key, const std::string& by,
                                   uint32_t t, uint32_t up, uint32_t hours, std::vector<std::string>* dropped) {
  date(t, up);
  if (!hours && !list.empty()) return list.back();
  while (list.size() >= MAX) {
    if (dropped) dropped->push_back(list.front().id);
    list.erase(list.begin());
  }
  GuestCode c;
  c.id = id;
  c.key = key;
  c.by = by.substr(0, 40);
  c.issued = t;
  c.up = t ? 0 : up;
  list.push_back(c);
  return list.back();
}

std::string GuestCodes::match(const std::string& key, uint32_t t, uint32_t up, uint32_t hours) const {
  if (key.size() < 12) return "";
  for (auto& c : list)
    if (sameSecret(key, c.key) && live(c, t, up, hours)) return c.id;
  return "";
}

const GuestCode* GuestCodes::find(const std::string& id) const {
  for (auto& c : list)
    if (c.id == id) return &c;
  return nullptr;
}

bool GuestCodes::remove(const std::string& id) {
  for (auto it = list.begin(); it != list.end(); ++it)
    if (it->id == id) {
      list.erase(it);
      return true;
    }
  return false;
}

std::vector<std::string> GuestCodes::clear() {
  std::vector<std::string> ids;
  for (auto& c : list) ids.push_back(c.id);
  list.clear();
  return ids;
}

std::vector<std::string> GuestCodes::prune(uint32_t t, uint32_t up, uint32_t hours) {
  std::vector<std::string> gone;
  date(t, up);
  for (auto it = list.begin(); it != list.end();)
    if (!live(*it, t, up, hours)) {
      gone.push_back(it->id);
      it = list.erase(it);
    } else {
      ++it;
    }
  return gone;
}

}  // namespace shantyman
