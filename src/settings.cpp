#include "settings.h"

#include <LittleFS.h>
#include <Preferences.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <nvs.h>

#include <set>
#include <string>
#include <vector>

#include "config.h"
#include "secure/accounts.h"
#include "secure/tls.h"
#include "storage.h"

namespace settings {

namespace {

// Steps that bring older settings forward, run once each in order at start (and again after a
// restore, from the backup's own version). Each must be safe to run twice and leave settings an
// older firmware can still read (docs/SETTINGS.md); raise VERSION with each new one.
struct Step {
  uint16_t to;
  const char* what;
  void (*run)();
};
const Step STEPS[] = {
    {1, "the settings as the first release saves them", nullptr},
};

const char* COPY = "/settings";       // the radio's own copy, in its downloads space
const char* MARKER = "/settings-id";  // pairs the files with these settings (the same id is in NVS)
SemaphoreHandle_t copyLock = nullptr;
String noticeText;

void forFiles(bool (*want)(Keep), const std::function<void(const String&)>& fn) {
  for (auto& p : FILES) {
    if (!want(p.keep)) continue;
    size_t n = strlen(p.path);
    if (p.path[n - 1] != '/') {
      if (LittleFS.exists(p.path)) fn(p.path);
      continue;
    }
    String dir(p.path);
    dir.remove(dir.length() - 1);
    if (!LittleFS.exists(dir)) continue;
    File d = LittleFS.open(dir);
    if (!d || !d.isDirectory()) continue;
    std::vector<String> names;
    for (File c = d.openNextFile(); c; c = d.openNextFile())
      if (!c.isDirectory() && !String(c.name()).endsWith(".tmp")) names.push_back(dir + "/" + c.name());
    d.close();
    for (auto& s : names) fn(s);
  }
}

void mkdirs(fs::FS& f, const String& path) {
  for (int s = path.indexOf('/', 1); s > 0; s = path.indexOf('/', s + 1)) f.mkdir(path.substring(0, s));
}

// Writes a whole file so a power cut leaves the old one or the new one.
bool writeWhole(fs::FS& f, const String& path, const uint8_t* data, size_t n) {
  mkdirs(f, path);
  String tmp = path + ".tmp";
  File w = f.open(tmp, "w");  // settings: elsewhere or files the registry lists (callers check)
  if (!w) return false;
  bool ok = w.write(data, n) == n;
  w.close();
  if (!ok) return f.remove(tmp), false;
  f.remove(path);
  return f.rename(tmp, path);
}

// Copies a file from one file system to another unless the copy there is already the same.
// True if it copied.
bool copyIfDifferent(fs::FS& from, const String& src, fs::FS& to, const String& dst) {
  File a = from.open(src, "r");
  if (!a || a.isDirectory()) return false;
  size_t n = a.size();
  std::vector<uint8_t> buf(n);
  if (n && a.read(buf.data(), n) != n) return false;
  a.close();
  if (to.exists(dst)) {
    File b = to.open(dst, "r");
    if (b && b.size() == n) {
      std::vector<uint8_t> old(n);
      bool same = (!n || b.read(old.data(), n) == n) && old == buf;
      b.close();
      if (same) return false;
    }
  }
  return writeWhole(to, dst, buf.data(), n);
}

void walk(fs::FS& f, const String& dir, const std::function<void(const String&)>& fn) {
  if (!f.exists(dir)) return;
  File d = f.open(dir);
  if (!d || !d.isDirectory()) return;
  std::vector<std::pair<String, bool>> items;
  for (File c = d.openNextFile(); c; c = d.openNextFile()) items.push_back({dir + "/" + c.name(), c.isDirectory()});
  d.close();
  for (auto& it : items) it.second ? walk(f, it.first, fn) : fn(it.first);
}

// The radio's own copy of every Backup and Carry file, in its downloads space (no update or USB
// flash touches that). Brought up to date every 10 minutes; what's gone is taken out of it too.
void syncCopy() {
  fs::FS* x = storage::fsFor(storage::Where::Radio);
  if (!x) return;  // no downloads space (the 16 MB board)
  std::set<std::string> kept;
  bool changed = false;
  int64_t space = storage::freeBytes(storage::Where::Radio);
  eachKeptFile([&](const String& path) {
    kept.insert(path.c_str());
    File f = LittleFS.open(path, "r");
    size_t n = f ? f.size() : 0;
    if (f) f.close();
    if (space >= 0 && (int64_t)n + 256 * 1024 > space) return;  // leave room for downloads
    changed |= copyIfDifferent(LittleFS, path, *x, COPY + path);
  });
  walk(*x, COPY, [&](const String& full) {
    String p = full.substring(strlen(COPY));
    if (!kept.count(p.c_str())) changed |= x->remove(full);
  });
  if (changed) storage::spaceChanged(storage::Where::Radio);
}

void copyTask(void*) {
  vTaskDelay(pdMS_TO_TICKS(90 * 1000));  // after start-up has settled
  for (;;) {
    xSemaphoreTake(copyLock, portMAX_DELAY);
    syncCopy();
    xSemaphoreGive(copyLock);
    vTaskDelay(pdMS_TO_TICKS(10 * 60 * 1000));
  }
}

// The web files were replaced without the radio's help (a USB flash, or a file system that had
// to be formatted): put every Backup and Carry file back from the radio's own copy.
int restoreFromCopy() {
  fs::FS* x = storage::fsFor(storage::Where::Radio);
  if (!x) return -1;
  int n = 0;
  walk(*x, COPY, [&](const String& full) {
    String p = full.substring(strlen(COPY));
    if (p.endsWith(".tmp") || pathKeep(p.c_str()) == Keep::Drop) return;
    if (copyIfDifferent(*x, full, LittleFS, p)) n++;
  });
  return n;
}

String readMarker() {
  if (!LittleFS.exists(MARKER)) return "";
  File f = LittleFS.open(MARKER, "r");
  String s = f ? f.readString() : String();
  s.trim();
  return s;
}

void writeMarker(const String& id) {
  File f = LittleFS.open("/settings-id", "w");
  if (f) f.print(id), f.close();
}

const char* typeName(nvs_type_t t) {
  switch (t) {
    case NVS_TYPE_U8: return "u8";
    case NVS_TYPE_I8: return "i8";
    case NVS_TYPE_U16: return "u16";
    case NVS_TYPE_I16: return "i16";
    case NVS_TYPE_U32: return "u32";
    case NVS_TYPE_I32: return "i32";
    case NVS_TYPE_U64: return "u64";
    case NVS_TYPE_I64: return "i64";
    case NVS_TYPE_STR: return "str";
    case NVS_TYPE_BLOB: return "blob";
    default: return nullptr;
  }
}

nvs_type_t typeOf(const char* name) {
  for (nvs_type_t t : {NVS_TYPE_U8, NVS_TYPE_I8, NVS_TYPE_U16, NVS_TYPE_I16, NVS_TYPE_U32, NVS_TYPE_I32, NVS_TYPE_U64,
                       NVS_TYPE_I64, NVS_TYPE_STR, NVS_TYPE_BLOB})
    if (!strcmp(typeName(t), name)) return t;
  return NVS_TYPE_ANY;
}

String toBase64(const uint8_t* data, size_t n) {
  size_t len = 0;
  mbedtls_base64_encode(nullptr, 0, &len, data, n);
  std::vector<unsigned char> out(len + 1);
  if (mbedtls_base64_encode(out.data(), out.size(), &len, data, n)) return "";
  return String((const char*)out.data(), len);
}

bool fromBase64(const char* s, std::vector<uint8_t>& out) {
  size_t len = 0, n = strlen(s);
  mbedtls_base64_decode(nullptr, 0, &len, (const unsigned char*)s, n);
  out.resize(len);
  return !mbedtls_base64_decode(out.data(), out.size(), &len, (const unsigned char*)s, n) && (out.resize(len), true);
}

void exportSpace(const char* ns, JsonObject out) {
  nvs_iterator_t it = nullptr;
  if (nvs_entry_find(NVS_DEFAULT_PART_NAME, ns, NVS_TYPE_ANY, &it) != ESP_OK) return;
  nvs_handle_t h;
  if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK) return nvs_release_iterator(it);
  JsonObject o;
  do {
    nvs_entry_info_t e;
    nvs_entry_info(it, &e);
    const char* type = typeName(e.type);
    if (!type || keyKeep(ns, e.key) != Keep::Backup) continue;
    JsonDocument v;
    char num[24];
    switch (e.type) {
      case NVS_TYPE_U8: { uint8_t x; if (nvs_get_u8(h, e.key, &x) == ESP_OK) v.set(x); } break;
      case NVS_TYPE_I8: { int8_t x; if (nvs_get_i8(h, e.key, &x) == ESP_OK) v.set(x); } break;
      case NVS_TYPE_U16: { uint16_t x; if (nvs_get_u16(h, e.key, &x) == ESP_OK) v.set(x); } break;
      case NVS_TYPE_I16: { int16_t x; if (nvs_get_i16(h, e.key, &x) == ESP_OK) v.set(x); } break;
      case NVS_TYPE_U32: { uint32_t x; if (nvs_get_u32(h, e.key, &x) == ESP_OK) v.set(x); } break;
      case NVS_TYPE_I32: { int32_t x; if (nvs_get_i32(h, e.key, &x) == ESP_OK) v.set(x); } break;
      case NVS_TYPE_U64: { uint64_t x; if (nvs_get_u64(h, e.key, &x) == ESP_OK) snprintf(num, sizeof num, "%llu", (unsigned long long)x), v.set(String(num)); } break;
      case NVS_TYPE_I64: { int64_t x; if (nvs_get_i64(h, e.key, &x) == ESP_OK) snprintf(num, sizeof num, "%lld", (long long)x), v.set(String(num)); } break;
      case NVS_TYPE_STR: {
        size_t len = 0;
        if (nvs_get_str(h, e.key, nullptr, &len) != ESP_OK) break;
        std::vector<char> b(len);
        if (nvs_get_str(h, e.key, b.data(), &len) == ESP_OK) v.set(String(b.data()));
      } break;
      case NVS_TYPE_BLOB: {
        size_t len = 0;
        if (nvs_get_blob(h, e.key, nullptr, &len) != ESP_OK) break;
        std::vector<uint8_t> b(len);
        if (nvs_get_blob(h, e.key, b.data(), &len) == ESP_OK) v.set(toBase64(b.data(), len));
      } break;
      default: break;
    }
    if (v.isNull()) continue;
    if (o.isNull()) o = out[String(ns)].to<JsonObject>();
    JsonArray a = o[String(e.key)].to<JsonArray>();
    a.add(type);
    a.add(v.as<JsonVariantConst>());
  } while (nvs_entry_next(&it) == ESP_OK);
  nvs_release_iterator(it);
  nvs_close(h);
}

bool importValue(nvs_handle_t h, const char* key, JsonArrayConst v) {
  nvs_type_t t = typeOf(v[0] | "");
  if (t == NVS_TYPE_ANY) return false;
  nvs_type_t had;
  if (nvs_find_key(h, key, &had) == ESP_OK && had != t) nvs_erase_key(h, key);  // a key never changes type; just in case
  JsonVariantConst x = v[1];
  // settings: keys the registry has as Backup (the caller checks each one)
  switch (t) {
    case NVS_TYPE_U8: return nvs_set_u8(h, key, x.as<uint8_t>()) == ESP_OK;
    case NVS_TYPE_I8: return nvs_set_i8(h, key, x.as<int8_t>()) == ESP_OK;
    case NVS_TYPE_U16: return nvs_set_u16(h, key, x.as<uint16_t>()) == ESP_OK;
    case NVS_TYPE_I16: return nvs_set_i16(h, key, x.as<int16_t>()) == ESP_OK;
    case NVS_TYPE_U32: return nvs_set_u32(h, key, x.as<uint32_t>()) == ESP_OK;
    case NVS_TYPE_I32: return nvs_set_i32(h, key, x.as<int32_t>()) == ESP_OK;
    case NVS_TYPE_U64: return nvs_set_u64(h, key, strtoull(x | "0", nullptr, 10)) == ESP_OK;
    case NVS_TYPE_I64: return nvs_set_i64(h, key, strtoll(x | "0", nullptr, 10)) == ESP_OK;
    case NVS_TYPE_STR: return x.is<const char*>() && nvs_set_str(h, key, x.as<const char*>()) == ESP_OK;
    case NVS_TYPE_BLOB: {
      std::vector<uint8_t> b;
      return x.is<const char*>() && fromBase64(x.as<const char*>(), b) && nvs_set_blob(h, key, b.data(), b.size()) == ESP_OK;
    }
    default: return false;
  }
}

bool isText(const std::vector<uint8_t>& b) {
  for (uint8_t c : b)
    if (c < 0x09 || (c > 0x0D && c < 0x20)) return false;
  return true;
}

}  // namespace

void eachKeptFile(const std::function<void(const String& path)>& fn) {
  forFiles([](Keep k) { return k != Keep::Drop; }, fn);
}

void holdCopy() {
  if (copyLock) xSemaphoreTake(copyLock, portMAX_DELAY);
}
void releaseCopy() {
  if (copyLock) xSemaphoreGive(copyLock);
}

void begin() {
  copyLock = xSemaphoreCreateMutex();
  Preferences p;
  p.begin("settings", false);
  String id = p.getString("id", "");
  uint16_t ver = p.getUShort("ver", 0);  // 0: never ran here (a fresh start, or a radio from before this)
  if (id.isEmpty()) {
    for (int i = 0; i < 4; i++) id += String(esp_random(), HEX);
    p.putString("id", id);
    writeMarker(id);
  } else if (readMarker() != id) {
    int n = restoreFromCopy();
    String msg = n > 0 ? "The web files were replaced from outside the radio (over USB), so it put your settings files back from its own copy."
                       : "The web files were replaced from outside the radio (over USB), and it had no copy of your settings files to put back: "
                         "restore a backup if stations or accounts are missing.";
    log_w("settings: web files replaced from outside; %d files put back from the radio's own copy", n);
    p.putString("notice", msg);
    writeMarker(id);
  }
  if (ver > VERSION) {
    log_w("settings: saved by a newer version (%u); this one is %u", ver, VERSION);
    p.putString("notice", "These settings were saved by a newer firmware. This one may not use all of them: update it again when you can.");
  }
  for (auto& s : STEPS) {
    if (s.to <= ver || s.to > VERSION) continue;
    log_i("settings: version %u (%s)", s.to, s.what);
    if (s.run) s.run();
    p.putUShort("ver", s.to);
  }
  p.putUShort("ver", VERSION);
  if (p.getString("fw", "") != FW_VERSION) p.putString("fw", FW_VERSION);
  noticeText = p.getString("notice", "");
  p.end();
  xTaskCreate(copyTask, "settingsCopy", 6144, nullptr, 1, nullptr);
}

void exportJson(JsonObject o) {
  o["settingsVersion"] = VERSION;
  JsonObject nvsOut = o["nvs"].to<JsonObject>();
  std::set<std::string> spaces;
  for (auto& k : KEYS)
    if (k.keep == Keep::Backup) spaces.insert(k.ns);
  for (auto& ns : spaces) exportSpace(ns.c_str(), nvsOut);
  JsonObject js = o["json"].to<JsonObject>(), tx = o["text"].to<JsonObject>(), bin = o["b64"].to<JsonObject>();
  forFiles([](Keep k) { return k == Keep::Backup; }, [&](const String& path) {
    File f = LittleFS.open(path, "r");
    if (!f) return;
    std::vector<uint8_t> b(f.size());
    size_t n = b.empty() ? 0 : f.read(b.data(), b.size());
    f.close();
    if (n != b.size()) return;
    if (path.endsWith(".json")) {
      JsonDocument d;
      if (!deserializeJson(d, (const char*)b.data(), b.size())) return (void)js[path].set(d.as<JsonVariantConst>());
    }
    if (isText(b)) tx[path] = std::string((const char*)b.data(), b.size());
    else bin[path] = toBase64(b.data(), b.size());
  });
}

bool importJson(JsonObjectConst o, String& err) {
  JsonObjectConst nvsIn = o["nvs"], js = o["json"], tx = o["text"], bin = o["b64"];
  // Nothing is written if the backup would leave the radio unusable.
  JsonVariantConst acc = js["/accounts.json"];
  if (!acc.isNull() && !(acc["accounts"].is<JsonArrayConst>() && acc["accounts"].size()))
    return err = "That backup has no accounts in it: restoring it would lock everyone out.", false;
  String why;
  bool certOk = !tx["/tls/cert.pem"].is<const char*>() || tls::check(tx["/tls/cert.pem"] | "", tx["/tls/key.pem"] | "", why);
  if (!certOk) log_w("settings: the backup's certificate won't do (%s): the radio keeps its own", why.c_str());
  bool ok = true;
  auto put = [&](const char* path, const uint8_t* data, size_t n) {
    if (!restorablePath(path)) {
      log_w("settings: %s isn't restored (not a Backup file)", path ? path : "?");
      return;
    }
    if (!certOk && !strncmp(path, "/tls/", 5)) return;
    ok &= writeWhole(LittleFS, path, data, n);
  };
  for (JsonPairConst kv : js) {
    String s;
    serializeJson(kv.value(), s);
    put(kv.key().c_str(), (const uint8_t*)s.c_str(), s.length());
  }
  for (JsonPairConst kv : tx) {
    const char* s = kv.value() | "";
    put(kv.key().c_str(), (const uint8_t*)s, strlen(s));
  }
  for (JsonPairConst kv : bin) {
    std::vector<uint8_t> b;
    if (fromBase64(kv.value() | "", b)) put(kv.key().c_str(), b.data(), b.size());
    else ok = false;
  }
  for (JsonPairConst sp : nvsIn) {
    const char* ns = sp.key().c_str();
    if (!backupSpace(ns)) continue;
    nvs_handle_t h;
    if (nvs_open(ns, NVS_READWRITE, &h) != ESP_OK) {
      ok = false;
      continue;
    }
    for (JsonPairConst kv : sp.value().as<JsonObjectConst>()) {
      const char* key = kv.key().c_str();
      if (strlen(key) >= NVS_KEY_NAME_MAX_SIZE || keyKeep(ns, key) != Keep::Backup) continue;
      if (!importValue(h, key, kv.value().as<JsonArrayConst>())) ok = false;
    }
    ok &= nvs_commit(h) == ESP_OK;
    nvs_close(h);
  }
  // New accounts: everyone signs in again (and no one stays signed in on the old passwords until
  // the restart).
  if (!acc.isNull()) {
    LittleFS.remove("/sessions.json");
    accounts::load();
  }
  // From the backup's own settings version: the steps since then run at the next start.
  Preferences p;
  p.begin("settings", false);
  p.putUShort("ver", o["settingsVersion"] | (uint16_t)1);
  p.end();
  if (!ok) err = "Some of the backup couldn't be written: check the radio's settings.";
  return true;
}

String notice() { return noticeText; }

void clearNotice() {
  noticeText = "";
  Preferences p;
  p.begin("settings", false);
  p.remove("notice");
  p.end();
}

}  // namespace settings
