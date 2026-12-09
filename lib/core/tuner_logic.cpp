#include "tuner_logic.h"
#include <cstring>
#include <cctype>

namespace shantyman {

TunerRange tunerRange(Band b) {
  switch (b) {
    case Band::AM: return {520, 1710, 10, false};    // a little past the dial's ends
    case Band::SW: return {9300, 15500, 5, false};   // the 31, 25 and 19 m broadcast bands
    case Band::FM: default: return {8750, 10800, 10, true};  // 87.5–108.0 MHz, 100 kHz steps
  }
}

uint16_t tunerUnits(Band b, uint32_t khz) {
  TunerRange r = tunerRange(b);
  uint32_t u = r.fm ? (khz + 5) / 10 : khz;
  if (u < r.from) u = r.from;
  if (u > r.to) u = r.to;
  return (uint16_t)u;
}

uint32_t tunerKhz(Band b, uint16_t units) { return tunerRange(b).fm ? (uint32_t)units * 10 : units; }

RadioPath radioPath(bool fitted, bool bandUsesReceiver, bool internetUp) {
  if (!fitted) return RadioPath::Stream;
  return bandUsesReceiver || !internetUp ? RadioPath::Receiver : RadioPath::Stream;
}

bool tunerOnStation(Band b, uint8_t rssi, uint8_t snr) {
  switch (b) {
    case Band::FM: return rssi >= 20 && snr >= 8;
    case Band::AM: return rssi >= 25 && snr >= 6;
    case Band::SW: default: return rssi >= 15 && snr >= 5;
  }
}

int tunerBars(Band b, uint8_t rssi, uint8_t snr) {
  if (!tunerOnStation(b, rssi, snr)) return snr >= 3 ? 1 : 0;
  int base = b == Band::FM ? 20 : b == Band::AM ? 25 : 15;
  int bars = 2 + (rssi >= base + 12) + (rssi >= base + 24 && snr >= 15);
  return bars > 4 ? 4 : bars;
}

std::string cleanRds(const char* s, size_t max) {
  std::string out;
  if (!s) return out;
  bool space = false;
  for (size_t i = 0; i < max && s[i]; i++) {  // reads at most max characters: s needn't end in a NUL
    unsigned char c = (unsigned char)s[i];
    if (c < 0x20 || c > 0x7e || c == '"' || c == '<' || c == '\\') c = ' ';
    if (c == ' ') { space = !out.empty(); continue; }
    if (space && out.size() + 1 < max) out += ' ';
    space = false;
    out += (char)c;
  }
  return out;
}

static std::string trimmed(const std::string& s) {
  size_t a = s.find_first_not_of(" -:*|"), b = s.find_last_not_of(" -:*|");
  return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
static std::string lowered(const std::string& s) {
  std::string o;
  for (char c : s) o += (char)tolower((unsigned char)c);
  return o;
}

bool splitRadioText(const std::string& rt0, std::string& artist, std::string& title) {
  artist.clear();
  title.clear();
  std::string rt = trimmed(rt0);
  // Lead-ins stations put first.
  for (const char* lead : {"now playing", "on air", "you're listening to", "you are listening to", "playing", "now"}) {
    std::string l = lowered(rt);
    if (l.rfind(lead, 0) == 0) {
      rt = trimmed(rt.substr(strlen(lead)));
      break;
    }
  }
  // Anything with a phone number or web address is the station talking, not a song.
  std::string l = lowered(rt);
  if (l.find("www.") != std::string::npos || l.find(".com") != std::string::npos || l.find("call ") != std::string::npos) return false;
  size_t dash = rt.find(" - ");
  if (dash == std::string::npos) dash = rt.find(" / ");
  if (dash != std::string::npos) {
    artist = trimmed(rt.substr(0, dash));
    title = trimmed(rt.substr(dash + 3));
  } else {
    size_t by = l.rfind(" by ");
    if (by == std::string::npos) return false;
    title = trimmed(rt.substr(0, by));
    artist = trimmed(rt.substr(by + 4));
  }
  if (artist.empty() || title.empty() || artist.size() > 40 || title.size() > 60) {
    artist.clear();
    title.clear();
    return false;
  }
  return true;
}

const char* rdsPtyName(int pty, bool rbds) {
  static const char* const RBDS[32] = {"", "News", "Information", "Sports", "Talk", "Rock", "Classic Rock", "Adult Hits",
                                        "Soft Rock", "Top 40", "Country", "Oldies", "Soft", "Nostalgia", "Jazz", "Classical",
                                        "Rhythm and Blues", "Soft R&B", "Language", "Religious Music", "Religious Talk",
                                        "Personality", "Public", "College", "", "", "", "", "", "Weather", "Emergency Test", "Emergency"};
  static const char* const RDS[32] = {"", "News", "Current Affairs", "Information", "Sport", "Education", "Drama", "Culture",
                                       "Science", "Varied", "Pop Music", "Rock Music", "Easy Listening", "Light Classical",
                                       "Serious Classical", "Other Music", "Weather", "Finance", "Children's", "Social Affairs",
                                       "Religion", "Phone-in", "Travel", "Leisure", "Jazz", "Country", "National Music",
                                       "Oldies", "Folk Music", "Documentary", "Alarm Test", "Alarm"};
  if (pty < 0 || pty > 31) return "";
  return rbds ? RBDS[pty] : RDS[pty];
}

uint32_t wbChannelKhz(int channel) { return channel >= 1 && channel <= 7 ? 162400 + (channel - 1) * 25 : 0; }
uint16_t wbUnits(uint32_t khz) { return (uint16_t)(khz * 10 / 25); }  // 2.5 kHz steps

std::vector<uint32_t> scanPlan(Band b) {
  std::vector<uint32_t> out;
  const BandInfo& i = bandInfo(b);
  if (b != Band::SW) {
    for (uint32_t k = i.minKhz; k <= i.maxKhz; k += i.stepKhz) out.push_back(k);
    return out;
  }
  static const uint32_t SEG[][2] = {{9400, 9900}, {11600, 12100}, {13570, 13870}, {15100, 15500}};
  for (auto& s : SEG)
    for (uint32_t k = s[0]; k <= s[1]; k += i.stepKhz) out.push_back(k);
  return out;
}

uint32_t scanSettleMs(Band b) { return b == Band::FM ? 70 : 90; }

std::vector<ScanHit> scanPeaks(Band b, const std::vector<ScanHit>& readings) {
  std::vector<ScanHit> out;
  uint32_t near = bandInfo(b).stepKhz * (b == Band::FM ? 2 : 1);  // FM spills further
  for (const ScanHit& h : readings) {
    if (!tunerOnStation(b, h.rssi, h.snr)) continue;
    if (!out.empty() && h.khz - out.back().khz <= near) {  // the same station seen next door
      ScanHit& p = out.back();
      if (h.rssi > p.rssi || (h.rssi == p.rssi && h.snr > p.snr)) p = h;
      continue;
    }
    out.push_back(h);
  }
  return out;
}

}  // namespace shantyman
