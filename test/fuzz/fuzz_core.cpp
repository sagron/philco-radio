// Fuzzes the parsers in lib/core with whatever libFuzzer makes up, under AddressSanitizer and
// UndefinedBehaviorSanitizer: anything that reads or writes out of bounds, overflows, uses freed
// memory or frees twice stops the run with a report. The first byte picks the parser; the rest is
// its input (as a string, a C string, samples or pulse timings). See the Makefile.
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "acme_logic.h"
#include "calendar.h"
#include "controls.h"
#include "eibi.h"
#include "extras.h"
#include "hub_logic.h"
#include "ir_decode.h"
#include "light_color.h"
#include "link_proto.h"
#include "local_fcc.h"
#include "location.h"
#include "pack_logic.h"
#include "same_decoder.h"
#include "settings_keep.h"
#include "spoken_numbers.h"
#include "station_table.h"
#include "subnets.h"
#include "tuner_logic.h"
#include "upnp.h"
#include "url_util.h"
#include "wx_alerts.h"

using namespace shantyman;

namespace {

// Splits the input in two at the first NUL (for functions that take two strings).
void halves(const std::string& s, std::string& a, std::string& b) {
  size_t z = s.find('\0');
  a = s.substr(0, z);
  b = z == std::string::npos ? std::string() : s.substr(z + 1);
}

std::vector<std::string> lines(const std::string& s) {
  std::vector<std::string> out;
  size_t at = 0;
  while (at <= s.size()) {
    size_t nl = s.find('\n', at);
    if (nl == std::string::npos) nl = s.size();
    out.push_back(s.substr(at, nl - at));
    at = nl + 1;
  }
  return out;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size < 1) return 0;
  const uint8_t pick = data[0];
  data++;
  size--;
  const std::string s((const char*)data, size);
  const std::string cs = s.substr(0, s.find('\0'));  // as a C string
  const char* c = cs.c_str();
  std::string a, b;
  halves(s, a, b);
  std::vector<int16_t> pcm(size / 2);  // aligned copies for the sample and timing parsers
  std::vector<uint16_t> pulses(size / 2);
  if (size >= 2) {
    memcpy(pcm.data(), data, pcm.size() * 2);
    memcpy(pulses.data(), data, pulses.size() * 2);
  }

  switch (pick % 18) {
    case 0: {  // EiBi schedule lines (fetched CSV)
      EibiRow r;
      parseEibiLine(s, r);
      latin1ToUtf8(s);
      EibiCollector col({{"BBC", "E"}, {"", ""}}, 2300, 26100, "B25");
      for (auto& l : lines(s)) col.feed(l);
      seasonFirstDay(cs);
      seasonLastDay(cs);
      if (parseEibiLine(cs, r)) {
        resolveEibiDates(r, "A26");
        eibiRowActive(r, "A26");
      }
      break;
    }
    case 1: {  // FCC station records (fetched)
      FccRecord r;
      parseFccLine(s, r);
      parseListLine(s, r);
      std::string base;
      usCallSign(s, &base);
      parseHHMM(s);
      break;
    }
    case 2: {  // UPnP / DLNA XML and SSDP (any host on the LAN)
      xmlUnescape(s);
      xmlEscape(s);
      size_t end = 0;
      xmlText(s, "Result", 0, &end);
      xmlText(s, "dc:title", s.size() / 2, &end);
      xmlAttr(s, "id");
      ssdpLocation(s);
      parseSsdpNotify(s);
      MediaServer m;
      parseMediaServer(s, "http://192.168.1.5:8200/desc.xml", m);
      parseBrowse(s);
      resolveUrl(a, b);
      urlHost(s);
      urlOrigin(s);
      libraryUrlsSafe(a, b);
      break;
    }
    case 3: {  // weather-radio SAME headers: text, then the demodulator on raw samples
      SameMessage m;
      if (parseSame(s, m)) sameIssued(m, 1767225600);
      sameFromNwsZone(s);
      SameVoter v;
      for (auto& l : lines(s)) v.burst(l, 1000);
      v.take(m, 9000);
      SameDemod d(22050);
      d.push(pcm.data(), pcm.size());
      std::string burst;
      while (d.pop(burst)) parseSame(burst, m);
      break;
    }
    case 4: {  // the panel link's frames and the role checks on commands and requests
      std::string json;
      linkDecode(s, json);
      linkEncode(s);
      Role r;
      roleFromName(c, r);
      commandAllowed(Role::Guest, c);
      commandNeedsConfirm(c);
      requestAllowed(Role::Limited, a.c_str(), b.c_str());
      requestNeedsConfirm(a.c_str(), b.c_str());
      break;
    }
    case 5: {  // IR pulse timings
      IrResult r = irDecode(pulses.data(), pulses.size());
      IrPresses p;
      p.feed(r, 100, true);
      p.feed(r, 700, true);
      irCodeValid(s);
      irButton(defaultControls(), s);
      break;
    }
    case 6: {  // weather alerts (fetched)
      wxParseTime(c);
      sameIsTest(c);
      sameEvent(c);
      WxRules rules = defaultWxRules();
      wxActions(rules, s);
      wxClip(s);
      wxDecide(rules, s, true, (size ? data[0] : 0) % 9, (int)(size * 37 % 2000) - 200);
      wxSameCodes(rules, s);
      break;
    }
    case 7: {  // certificates: DER signatures and domain names (ACME server, admin input)
      uint8_t raw[64];
      derSigToRaw(data, size, raw);
      b64url(data, size);
      zoneCandidates(s);
      validCertDomain(s);
      challengeName(s);
      dns01Value(a, b);
      break;
    }
    case 8: {  // the control map's bindings (restored backups, the app)
      Binding bd;
      if (parseBinding(s, bd)) formatBinding(bd);
      WireSrc w;
      parseWireSrc(s, w);
      KnobType k;
      parseKnobType(s, k);
      ControlMap m = defaultControls();
      tapFor(m, 'k', (int)(int8_t)(size ? data[0] : 0), s);
      holdFor(m, 'b', (int)size - 3, s);
      turnFor(m, (int)(int8_t)(size > 1 ? data[1] : 0), s);
      break;
    }
    case 9: {  // dates, day specs, coordinates
      parseIsoDate(s);
      parseDaySpec(s);
      double lat, lon;
      parseCoords(s, lat, lon);
      break;
    }
    case 10: {  // which settings a backup may write
      settings::keyMatches(a.c_str(), b.c_str());
      settings::keyKeep(a.c_str(), b.c_str());
      settings::pathKeep(c);
      settings::restorablePath(c);
      settings::backupSpace(c);
      break;
    }
    case 11: {  // URLs and addresses
      urlEncode(s);
      hexDecode(s);
      uint32_t ip;
      parseIPv4(s, ip);
      std::vector<Subnet> nets;
      parseSubnets(s, nets);
      break;
    }
    case 12: {  // content packs and updates (fetched manifests)
      normalizeLibraryUrl(s);
      packIdOk(s);
      packPathOk(s);
      pathBaseName(s);
      sha256HexOk(s);
      packFolder(s);
      versionNewer(a, b);
      isStreamContentType(s);
      break;
    }
    case 13: {  // voice clips: ids and WAV headers (downloaded)
      Band band;
      uint32_t khz;
      parseFrequencyClipId(c, band, khz);
      size_t start, len;
      WavFormat f;
      wavSamples(data, size, start, len, f);
      unitStandIns(s);
      break;
    }
    case 14: {  // HTTP request pieces (anyone who can reach the radio)
      cookieValue(a, b.c_str());
      pathOnly(s);
      queryParam(a, b.c_str());
      plainPath(s);
      publicAssetPath(s);
      validProfileId(s);
      validPin(s);
      validName(s);
      validPassword(s);
      validHexColor(s);
      sameOrigin(a, b);
      crossSiteApiRequest(a, b);
      deviceName(s);
      sameSecret(a, b);
      break;
    }
    case 15: {  // broadcast RDS text, unterminated: cleanRds must stop at max
      std::vector<char> buf(data, data + size);  // no terminator on purpose
      cleanRds(buf.data(), buf.size());
      std::string artist, title;
      splitRadioText(s, artist, title);
      rdsPtyName((int)(int8_t)(size ? data[0] : 0), size & 1);
      uint32_t rgbw;
      rgbHexToRgbw(s, rgbw);
      break;
    }
    case 16: {  // RDS text with a short max over a longer buffer
      if (size) cleanRds((const char*)data, data[0] % (size + 1));
      break;
    }
    case 17: {  // station table times
      parseHHMM(cs);
      break;
    }
  }
  return 0;
}
