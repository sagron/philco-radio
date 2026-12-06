#include "same_decoder.h"

#include <ctype.h>
#include <math.h>
#include <string.h>

namespace shantyman {

static const float BAUD = 520.83f, MARK = 2083.3f, SPACE = 1562.5f;
static const float TWO_PI = 6.28318531f;

// ---------- the header
static bool digits(const std::string& s, size_t at, size_t n) {
  if (at + n > s.size()) return false;
  for (size_t i = at; i < at + n; i++)
    if (!isdigit((unsigned char)s[i])) return false;
  return true;
}
static bool letters(const std::string& s, size_t at, size_t n) {
  if (at + n > s.size()) return false;
  for (size_t i = at; i < at + n; i++)
    if (!isupper((unsigned char)s[i])) return false;
  return true;
}
static int num(const std::string& s, size_t at, size_t n) { return atoi(s.substr(at, n).c_str()); }

bool parseSame(const std::string& s, SameMessage& out) {
  out = SameMessage();
  if (s.compare(0, 4, "NNNN") == 0) {
    out.eom = true;
    return true;
  }
  // ZCZC-ORG-EEE-
  if (s.compare(0, 5, "ZCZC-") || !letters(s, 5, 3) || s.size() < 13 || s[8] != '-' || !letters(s, 9, 3) || s[12] != '-') return false;
  out.org = s.substr(5, 3);
  out.event = s.substr(9, 3);
  size_t i = 13;
  for (;;) {  // PSSCCC, then '-' for another or '+' for the end of the list (31 at most)
    if (!digits(s, i, 6) || i + 6 >= s.size() || out.locations.size() >= 31) return false;
    out.locations.push_back(s.substr(i, 6));
    char c = s[i + 6];
    i += 7;
    if (c == '+') break;
    if (c != '-') return false;
  }
  // TTTT-JJJHHMM-LLLLLLLL-
  if (!digits(s, i, 4) || i + 4 >= s.size() || s[i + 4] != '-') return false;
  int ph = num(s, i, 2), pm = num(s, i + 2, 2);
  if (pm > 59) return false;
  out.purgeMinutes = ph * 60 + pm;
  i += 5;
  if (!digits(s, i, 7) || i + 7 >= s.size() || s[i + 7] != '-') return false;
  out.issueDay = num(s, i, 3);
  out.issueHour = num(s, i + 3, 2);
  out.issueMinute = num(s, i + 5, 2);
  if (out.issueDay < 1 || out.issueDay > 366 || out.issueHour > 23 || out.issueMinute > 59) return false;
  i += 8;
  size_t dash = s.find('-', i);
  if (dash == std::string::npos || dash == i || dash - i > 8) return false;
  out.sender = s.substr(i, dash - i);
  for (char c : out.sender)
    if (c < 0x20 || c > 0x7E) return false;
  return true;
}

static std::string six(const std::string& code) {
  if (code.size() == 6) return code;
  if (code.size() == 5) return "0" + code;
  return "";
}

bool sameCovers(const std::vector<std::string>& locations, const std::vector<std::string>& mine) {
  if (mine.empty()) return true;
  for (const std::string& l0 : locations) {
    std::string l = six(l0);
    if (l.empty()) continue;
    for (const std::string& m0 : mine) {
      std::string m = six(m0);
      if (m.empty() || l.compare(1, 2, m, 1, 2)) continue;  // another state
      if (!l.compare(3, 3, "000")) return true;             // the whole state
      if (l.compare(3, 3, m, 3, 3)) continue;               // another county
      if (l[0] == '0' || m[0] == '0' || l[0] == m[0]) return true;
    }
  }
  return false;
}

static int64_t daysFromCivil(int y, int m, int d) {  // days since 1970-01-01
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  int64_t yoe = y - era * 400;
  int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

int64_t sameIssued(const SameMessage& m, int64_t nowUnix) {
  if (nowUnix < 1700000000 || m.eom || m.issueDay < 1) return 0;
  int64_t day = nowUnix / 86400;
  int y = 1970 + (int)(day / 366);
  while (daysFromCivil(y + 1, 1, 1) <= day) y++;
  int64_t best = 0, bestGap = -1;
  for (int yy = y - 1; yy <= y + 1; yy++) {
    int64_t t = (daysFromCivil(yy, 1, 1) + m.issueDay - 1) * 86400 + m.issueHour * 3600 + m.issueMinute * 60;
    int64_t gap = t > nowUnix ? t - nowUnix : nowUnix - t;
    if (bestGap < 0 || gap < bestGap) best = t, bestGap = gap;
  }
  return best;
}

std::string sameFromNwsZone(const std::string& zone) {
  // US states, DC and territories: postal code → FIPS state code.
  static const char* const T[][2] = {
      {"AL", "01"}, {"AK", "02"}, {"AZ", "04"}, {"AR", "05"}, {"CA", "06"}, {"CO", "08"}, {"CT", "09"}, {"DE", "10"},
      {"DC", "11"}, {"FL", "12"}, {"GA", "13"}, {"HI", "15"}, {"ID", "16"}, {"IL", "17"}, {"IN", "18"}, {"IA", "19"},
      {"KS", "20"}, {"KY", "21"}, {"LA", "22"}, {"ME", "23"}, {"MD", "24"}, {"MA", "25"}, {"MI", "26"}, {"MN", "27"},
      {"MS", "28"}, {"MO", "29"}, {"MT", "30"}, {"NE", "31"}, {"NV", "32"}, {"NH", "33"}, {"NJ", "34"}, {"NM", "35"},
      {"NY", "36"}, {"NC", "37"}, {"ND", "38"}, {"OH", "39"}, {"OK", "40"}, {"OR", "41"}, {"PA", "42"}, {"RI", "44"},
      {"SC", "45"}, {"SD", "46"}, {"TN", "47"}, {"TX", "48"}, {"UT", "49"}, {"VT", "50"}, {"VA", "51"}, {"WA", "53"},
      {"WV", "54"}, {"WI", "55"}, {"WY", "56"}, {"AS", "60"}, {"GU", "66"}, {"MP", "69"}, {"PR", "72"}, {"VI", "78"},
  };
  // "OKC109", or a whole zone URL ending in it
  std::string z = zone.size() > 6 ? zone.substr(zone.size() - 6) : zone;
  if (z.size() != 6 || z[2] != 'C' || !digits(z, 3, 3)) return "";
  for (auto& e : T)
    if (!z.compare(0, 2, e[0])) return std::string("0") + e[1] + z.substr(3);
  return "";
}

// ---------- the demodulator
// Two sliding one-bit correlators (mark and space); whichever has more energy is the bit. Mark is
// four cycles a bit and space three, so over one bit they don't leak into each other. The bit clock
// follows the zero crossings of the difference: those come half a bit before the window lines up
// with a whole bit.
SameDemod::SameDemod(float sampleRate)
    : fs_(sampleRate), spb_(sampleRate / BAUD), n_((size_t)lroundf(sampleRate / BAUD)),
      mStep_(TWO_PI * MARK / sampleRate), sStep_(TWO_PI * SPACE / sampleRate) {
  if (n_ < 4) n_ = 4;
  mc_.assign(n_, 0);
  ms_.assign(n_, 0);
  sc_.assign(n_, 0);
  ss_.assign(n_, 0);
}

void SameDemod::push(const int16_t* samples, size_t n) {
  for (size_t i = 0; i < n; i++) {
    float x = samples[i];
    dc_ += (x - dc_) * 0.002f;  // the ADC's bias
    sample((x - dc_) * (1.0f / 32768.0f));
  }
}

bool SameDemod::pop(std::string& burst) {
  if (out_.empty()) return false;
  burst = out_.front();
  out_.erase(out_.begin());
  return true;
}

void SameDemod::sample(float x) {
  float a = x * cosf(mPhase_), b = x * sinf(mPhase_), c = x * cosf(sPhase_), d = x * sinf(sPhase_);
  mPhase_ += mStep_;
  if (mPhase_ > TWO_PI) mPhase_ -= TWO_PI;
  sPhase_ += sStep_;
  if (sPhase_ > TWO_PI) sPhase_ -= TWO_PI;
  mi_ += a - mc_[pos_];
  mq_ += b - ms_[pos_];
  si_ += c - sc_[pos_];
  sq_ += d - ss_[pos_];
  mc_[pos_] = a, ms_[pos_] = b, sc_[pos_] = c, ss_[pos_] = d;
  if (++pos_ == n_) pos_ = 0;
  if (++sinceExact_ >= n_ * 64) {  // now and then: the sums afresh, so rounding can't build up
    sinceExact_ = 0;
    mi_ = mq_ = si_ = sq_ = 0;
    for (size_t i = 0; i < n_; i++) mi_ += mc_[i], mq_ += ms_[i], si_ += sc_[i], sq_ += ss_[i];
  }
  if (filled_ < n_) {
    filled_++;
    return;
  }
  float diff = (mi_ * mi_ + mq_ * mq_) - (si_ * si_ + sq_ * sq_);
  clock_ += 1;
  if ((diff > 0) != (last_ > 0)) clock_ -= (clock_ - spb_ * 0.5f) * 0.3f;  // a transition: half a bit from a sampling point
  last_ = diff;
  if (clock_ >= spb_) {
    clock_ -= spb_;
    takeBit(diff > 0);
  }
}

void SameDemod::hunt() {
  bitsInByte_ = -1;
  preambleSeen_ = 0;
  text_.clear();
  dashesAfterPlus_ = -1;
}

void SameDemod::takeBit(int b) {
  shift_ = (uint8_t)((shift_ >> 1) | (b ? 0x80 : 0));  // least significant bit first
  if (bitsInByte_ < 0) {
    if (shift_ == 0xAB) bitsInByte_ = 0, preambleSeen_ = 1, text_.clear(), dashesAfterPlus_ = -1;
    return;
  }
  if (++bitsInByte_ < 8) return;
  bitsInByte_ = 0;
  uint8_t c = shift_;
  if (text_.empty() && c == 0xAB) {
    preambleSeen_++;
    return;
  }
  if (preambleSeen_ < 3 || c < 0x20 || c > 0x7E) return hunt();  // not a burst after all, or it ended early
  text_ += (char)c;
  if (text_.size() <= 4) {
    if (strncmp(text_.c_str(), "ZCZC", text_.size()) && strncmp(text_.c_str(), "NNNN", text_.size())) return hunt();
    if (text_ == "NNNN") {
      out_.push_back(text_);
      return hunt();
    }
    return;
  }
  if (c == '+' && dashesAfterPlus_ < 0) dashesAfterPlus_ = 0;
  else if (c == '-' && dashesAfterPlus_ >= 0 && ++dashesAfterPlus_ == 3) {  // TTTT- JJJHHMM- LLLLLLLL-: the end
    out_.push_back(text_);
    return hunt();
  }
  if (text_.size() > 268) hunt();
}

// ---------- three copies
void SameVoter::burst(const std::string& text, uint32_t nowMs) {
  bool eom = !text.compare(0, 4, "NNNN");
  // The other copies of a message just taken: ignored.
  if (anyDone_ && nowMs - doneAt_ < 5000 && eom == doneEom_) return;
  if (!copies_.empty() && (nowMs - at_ > 6000 || (copies_[0].compare(0, 4, "NNNN") == 0) != eom)) copies_.clear(), ready_ = false;
  if (copies_.empty()) at_ = nowMs;
  for (const std::string& c : copies_)
    if (c == text) {
      chosen_ = text;
      ready_ = true;
      return;
    }
  copies_.push_back(text);
  if (copies_.size() == 3) {  // all different: character by character, the majority
    std::string v = copies_[0];
    size_t n = std::min(copies_[0].size(), std::min(copies_[1].size(), copies_[2].size()));
    for (size_t i = 0; i < n; i++)
      if (copies_[1][i] == copies_[2][i]) v[i] = copies_[1][i];
    chosen_ = v;
    ready_ = true;
  }
}

bool SameVoter::take(SameMessage& msg, uint32_t nowMs, uint32_t waitMs) {
  if (!ready_ && !(copies_.size() && nowMs - at_ > waitMs)) return false;
  std::vector<std::string> tries;
  if (ready_) tries.push_back(chosen_);
  for (const std::string& c : copies_) tries.push_back(c);
  copies_.clear();
  ready_ = false;
  for (const std::string& t : tries)
    if (parseSame(t, msg)) {
      anyDone_ = true;
      doneAt_ = nowMs;
      doneEom_ = msg.eom;
      return true;
    }
  return false;
}

}  // namespace shantyman
