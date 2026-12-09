#include "rollback.h"
#include "logbuf.h"

#include <Preferences.h>
#include <esp_ota_ops.h>

#include "hub_logic.h"

namespace rollback {

static bool trial = false;
static String noticeText, badVer;

void begin() {
  Preferences p;
  p.begin("rb", false);
  trial = p.getBool("trial", false);
  noticeText = p.getString("notice", "");
  badVer = p.getString("bad", "");
  if (trial) {
    int starts = p.getUChar("starts", 0) + 1;
    p.putUChar("starts", starts);
    if (shantyman::shouldRollBack(true, starts)) {
      String prev = p.getString("prev", ""), ver = p.getString("ver", "");
      const esp_partition_t* part =
          prev.length() ? esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, prev.c_str()) : nullptr;
      p.putBool("trial", false);
      if (part && part != esp_ota_get_running_partition() && esp_ota_set_boot_partition(part) == ESP_OK) {
        p.putString("notice", "Version " + ver + " didn't start properly, so the radio went back to the version it had before.");
        p.putString("bad", ver);
        p.end();
        delay(100);
        ESP.restart();
      }
    }
  }
  p.end();
}

void markPending(const String& version) {
  const esp_partition_t* running = esp_ota_get_running_partition();
  Preferences p;
  p.begin("rb", false);
  p.putBool("trial", true);
  p.putUChar("starts", 0);
  p.putString("prev", running ? running->label : "");
  p.putString("ver", version);
  p.end();
}

void loop(uint32_t now, bool online) {
  if (!trial) return;
  static uint32_t onlineSince = 0;
  if (!online) {
    onlineSince = 0;
    // Not online 10 min after starting on trial (a version that broke Wi-Fi): counts as a failed start.
    if (now > 10UL * 60 * 1000) ESP.restart();
    return;
  }
  if (!onlineSince) onlineSince = now ? now : 1;
  if (now - onlineSince < 60000) return;
  trial = false;
  Preferences p;
  p.begin("rb", false);
  p.putBool("trial", false);
  p.putUChar("starts", 0);
  p.end();
  log_event("rollback: this version is good");
}

String notice() { return noticeText; }
String badVersion() { return badVer; }
void clearNotice() {
  noticeText = "";
  Preferences p;
  p.begin("rb", false);
  p.remove("notice");
  p.end();
}

}  // namespace rollback
