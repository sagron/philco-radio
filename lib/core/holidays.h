#pragma once
// Holiday built-ins (moods and lighting scenes): Christmas, Hanukkah, New Year's Eve, Valentine's
// Day, St. Patrick's Day, Fourth of July, Halloween, Thanksgiving. Each has a season (month*100 +
// day, from..to, may wrap past New Year) when the app and the display offer it up front; outside
// it, it's still there under "More holidays", and by voice.
#include <stdint.h>

namespace shantyman {

struct HolidaySeason {
  uint16_t from = 0, to = 0;  // MMDD
};
// The season of a holiday mood or scene by its built-in id; false for anything else.
bool holidaySeason(const char* id, HolidaySeason& out);
bool inSeason(const HolidaySeason& s, int month, int day);

}  // namespace shantyman
