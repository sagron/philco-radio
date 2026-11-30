#include "holidays.h"

#include <string.h>

namespace shantyman {

namespace {
struct Row {
  const char* mood;
  const char* scene;
  uint16_t from, to;
};
// Seasons are generous: Hanukkah moves with the Hebrew calendar (late Nov to early Jan) and
// Thanksgiving with the fourth Thursday of November.
const Row ROWS[] = {
    {"christmas", "christmas", 1125, 1226},
    {"hanukkah", "hanukkah", 1120, 105},
    {"new-years-eve", "new-year", 1226, 102},
    {"valentines-day", "valentine", 207, 215},
    {"st-patricks-day", "shamrock", 310, 318},
    {"fourth-of-july", "fireworks", 628, 705},
    {"halloween", "halloween", 1001, 1101},
    {"thanksgiving", "harvest", 1115, 1130},
};
}  // namespace

bool holidaySeason(const char* id, HolidaySeason& out) {
  if (!id) return false;
  for (const Row& r : ROWS)
    if (!strcmp(id, r.mood) || !strcmp(id, r.scene)) {
      out.from = r.from;
      out.to = r.to;
      return true;
    }
  return false;
}

bool inSeason(const HolidaySeason& s, int month, int day) {
  int d = month * 100 + day;
  return s.from <= s.to ? (d >= s.from && d <= s.to) : (d >= s.from || d <= s.to);
}

}  // namespace shantyman
