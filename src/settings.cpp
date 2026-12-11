#include "settings.h"
#include "logbuf.h"

#include <LittleFS.h>
#include <Preferences.h>
#include <esp_random.h>
#include <mbedtls/base64.h>
#include <freertos/timers.h>
#include <nvs.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "config.h"
#include "mem.h"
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

// Writes a whole file so a power cut, a full file system or a short write leaves the old one:
// path.tmp, then renamed over it in one step (LittleFS replaces the old file as it renames).
bool writeWhole(fs::FS& f, const String& path, const uint8_t* data, size_t n) {
  mkdirs(f, path);
  String tmp = path + ".tmp";
  File w = f.open(tmp, "w");  // settings: elsewhere or files the registry lists (callers check)
  if (!w) return false;
  bool ok = w.write(data, n) == n;
  w.close();
  if (!ok || !f.rename(tmp, path)) return f.remove(tmp), false;
  return true;
}

// The same for JSON, written straight from the document (no copy of it in memory).
bool writeJsonWhole(const String& path, JsonVariantConst v) {
  mkdirs(LittleFS, path);
  String tmp = path + ".tmp";
  File w = LittleFS.open(tmp, "w");  // settings: callers of saveJson() (every file: tools/check_settings.py)
  if (!w) return false;
  size_t want = measureJson(v);
  bool ok = serializeJson(v, w) == want;
  w.close();
  if (!ok || !LittleFS.rename(tmp, path)) return LittleFS.remove(tmp), false;
  return true;
}

// Files that couldn't be read for lack of memory: not saved over until the radio restarts. A
// fixed table, since it fills when memory is short; if it's full, nothing is saved until then.
std::mutex unloadedLock;
char unloaded[8][48];
bool unloadedFull = false;

void markUnloaded(const char* path) {
  std::lock_guard<std::mutex> g(unloadedLock);
  for (auto& u : unloaded)
    if (!u[0] || !strcmp(u, path)) {
      if (strlen(path) >= sizeof u) break;
      strcpy(u, path);
      return;
    }
  unloadedFull = true;
}

bool isUnloaded(const char* path) {
  std::lock_guard<std::mutex> g(unloadedLock);
  if (unloadedFull) return true;
  for (auto& u : unloaded)
    if (u[0] && !strcmp(u, path)) return true;
  return false;
}

static std::atomic<bool> paused{false};

bool maySave(const char* path) {
  if (paused) {
    log_w("settings: %s not saved: the web files are being replaced just now", path);
    return false;
  }
  if (!isUnloaded(path)) return true;
  log_e("settings: %s not saved: it couldn't be read for lack of memory, so saving now would lose what's in it "
        "(restart the radio)", path);
  return false;
}

// Copies a file from one file system to another a piece at a time (a recording can be bigger than
// the memory there is), unless the copy there is already the same. 1 if it copied, 0 if it was
// the same, -1 if it couldn't (then the old copy stays as it was).
int copyIfDifferent(fs::FS& from, const String& src, fs::FS& to, const String& dst) {
  Scratch a(4096), b(4096);
  if (!a.ok() || !b.ok()) return -1;
  File in = from.open(src, "r");
  if (!in || in.isDirectory()) return -1;
  size_t n = in.size();
  if (to.exists(dst)) {
    File old = to.open(dst, "r");
    bool same = old && old.size() == n;
    for (size_t done = 0; same && done < n;) {
      size_t k = in.read(a.data(), std::min(a.size(), n - done));
      same = k > 0 && old.read(b.data(), k) == k && !memcmp(a.data(), b.data(), k);
      done += k;
    }
    if (same) return 0;
    if (!in.seek(0)) return -1;
  }
  mkdirs(to, dst);
  String tmp = dst + ".tmp";
  File w = to.open(tmp, "w");  // settings: elsewhere or files the registry lists (callers check)
  if (!w) return -1;
  bool ok = true;
  for (size_t done = 0; ok && done < n;) {
    size_t k = in.read(a.data(), std::min(a.size(), n - done));
    ok = k > 0 && w.write(a.data(), k) == k;
    done += k;
  }
  w.close();
  if (!ok || !to.rename(tmp, dst)) return to.remove(tmp), -1;
  return 1;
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
  // Out of memory partway: this pass stops (nothing is taken out of the copy on a partial list),
  // and the next one, in 10 minutes, tries again.
  try {
    std::set<std::string> kept;
    bool changed = false;
    int failed = 0;
    int64_t space = storage::freeBytes(storage::Where::Radio);
    eachKeptFile([&](const String& path) {
      kept.insert(path.c_str());
      File f = LittleFS.open(path, "r");
      size_t n = f ? f.size() : 0;
      if (f) f.close();
      if (space >= 0 && (int64_t)n + 256 * 1024 > space) return;  // leave room for downloads
      int r = copyIfDifferent(LittleFS, path, *x, COPY + path);
      changed |= r > 0;
      failed += r < 0;
    });
    if (failed) log_w("settings: %d files didn't go into the radio's own copy this time", failed);
    walk(*x, COPY, [&](const String& full) {
      String p = full.substring(strlen(COPY));
      if (!kept.count(p.c_str())) changed |= x->remove(full);
    });
    if (changed) storage::spaceChanged(storage::Where::Radio);
  } catch (const std::bad_alloc&) {
    log_e("settings: out of memory bringing the radio's own copy up to date; trying again later");
  }
}

// Every 10 minutes (the first 90 s after start, once things have settled), in a task made for it
// (mem::OnDemand) rather than one sleeping in between. Two file systems deep: 8 kB of stack.
void copyWork() {
  xSemaphoreTake(copyLock, portMAX_DELAY);
  syncCopy();
  xSemaphoreGive(copyLock);
}
mem::OnDemand copyJob("settingsCopy", 8192, copyWork);
void copyTimer(TimerHandle_t t) {
  copyJob.kick();
  xTimerChangePeriod(t, pdMS_TO_TICKS(10 * 60 * 1000), 0);  // after the first: every 10 minutes
}

// The web files were replaced without the radio's help (a USB flash, or a file system that had
// to be formatted): put every Backup and Carry file back from the radio's own copy.
int restoreFromCopy() {
  fs::FS* x = storage::fsFor(storage::Where::Radio);
  if (!x) return -1;
  int n = 0, failed = 0;
  walk(*x, COPY, [&](const String& full) {
    String p = full.substring(strlen(COPY));
    if (p.endsWith(".tmp") || pathKeep(p.c_str()) == Keep::Drop) return;
    int r = copyIfDifferent(*x, full, LittleFS, p);
    n += r > 0;
    failed += r < 0;
  });
  if (failed) log_e("settings: %d files couldn't be put back from the radio's own copy", failed);
  return n;
}

// The marker's id; "" if there's none. False if it couldn't be read (then nothing is decided on it).
bool readMarker(String& id) {
  Read r = readText(MARKER, id);
  id.trim();
  return r != Read::Failed;
}

void writeMarker(const String& id) {
  saveFile("/settings-id", id);  // if it doesn't go in (it's logged), the next start puts the files back from the copy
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

bool toBase64(const uint8_t* data, size_t n, String& s) {
  size_t len = 0;
  mbedtls_base64_encode(nullptr, 0, &len, data, n);
  Scratch out(len + 1);
  if (!out.ok() || mbedtls_base64_encode(out.data(), out.size(), &len, data, n)) return false;
  s = String(out.chars(), len);
  return s.length() == len;  // a String that couldn't get its memory is left empty
}

// Decodes into a Scratch of the right size; out.size() is then the decoded length's upper bound,
// and len the decoded length. False if it isn't base64 or there's no memory for it.
bool fromBase64(const char* s, std::unique_ptr<Scratch>& out, size_t& len) {
  size_t n = strlen(s);
  len = 0;
  mbedtls_base64_decode(nullptr, 0, &len, (const unsigned char*)s, n);
  out.reset(new (std::nothrow) Scratch(len));
  return out && out->ok() && !mbedtls_base64_decode(out->data(), out->size(), &len, (const unsigned char*)s, n);
}

// False if a value couldn't be read for lack of memory.
bool exportSpace(const char* ns, JsonObject out) {
  nvs_iterator_t it = nullptr;
  if (nvs_entry_find(NVS_DEFAULT_PART_NAME, ns, NVS_TYPE_ANY, &it) != ESP_OK) return true;  // nothing saved there
  nvs_handle_t h;
  if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK) return nvs_release_iterator(it), true;
  bool ok = true;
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
        Scratch b(len);
        if (!b.ok()) ok = false;
        else if (nvs_get_str(h, e.key, b.chars(), &len) == ESP_OK) v.set(b.chars());
      } break;
      case NVS_TYPE_BLOB: {
        size_t len = 0;
        if (nvs_get_blob(h, e.key, nullptr, &len) != ESP_OK) break;
        Scratch b(len);
        String s;
        if (!b.ok()) ok = false;
        else if (nvs_get_blob(h, e.key, b.data(), &len) == ESP_OK) {
          if (toBase64(b.data(), len, s)) v.set(s);
          else ok = false;
        }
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
  return ok;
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
      std::unique_ptr<Scratch> b;
      size_t len;
      return x.is<const char*>() && fromBase64(x.as<const char*>(), b, len) && nvs_set_blob(h, key, b->data(), len) == ESP_OK;
    }
    default: return false;
  }
}

bool isText(const uint8_t* b, size_t n) {
  for (size_t i = 0; i < n; i++)
    if (b[i] < 0x09 || (b[i] > 0x0D && b[i] < 0x20)) return false;
  return true;
}

}  // namespace

void pauseFiles(bool p) { paused = p; }
bool filesPaused() { return paused; }

void eachKeptFile(const std::function<void(const String& path)>& fn) {
  forFiles([](Keep k) { return k != Keep::Drop; }, fn);
}

void holdCopy() {
  if (copyLock) xSemaphoreTake(copyLock, portMAX_DELAY);
}
void releaseCopy() {
  if (copyLock) xSemaphoreGive(copyLock);
}

// A kept file changed: bring the radio's own copy up to date within 20 s, not at the next 10-minute
// round, so web files uploaded over USB soon after (say, just after signing in) don't lose it.
// Started by the first change and not pushed back by later ones, so busy saving can't hold it off.
TimerHandle_t soonTimer = nullptr;
void soonTimerFired(TimerHandle_t) { copyJob.kick(); }
void copySoon(const char* path) {
  if (soonTimer && pathKeep(path) != Keep::Drop && !xTimerIsTimerActive(soonTimer)) xTimerStart(soonTimer, 0);
}

bool saveJson(const char* path, const JsonDocument& doc) {
  if (doc.overflowed()) {
    log_e("settings: %s not saved: the radio ran out of memory while making it", path);
    return false;
  }
  return saveJson(path, doc.as<JsonVariantConst>());  // settings: callers of saveJson() (their paths are checked)
}

bool saveJson(const char* path, JsonVariantConst v) {
  if (!maySave(path)) return false;
  if (writeJsonWhole(path, v)) return copySoon(path), true;
  log_e("settings: %s couldn't be written (is the file system full?)", path);
  return false;
}

bool saveFile(const char* path, const uint8_t* data, size_t n) {
  if (!maySave(path)) return false;
  if (writeWhole(LittleFS, path, data, n)) return copySoon(path), true;
  log_e("settings: %s couldn't be written (is the file system full?)", path);
  return false;
}

bool saveFile(const char* path, const String& text) {
  return saveFile(path, (const uint8_t*)text.c_str(), text.length());  // settings: callers of saveFile() (their paths are checked)
}

DeserializationError loadJson(const char* path, JsonDocument& doc) {
  doc.clear();
  if (!LittleFS.exists(path)) return DeserializationError::EmptyInput;
  File f = LittleFS.open(path, "r");
  if (!f) return DeserializationError::EmptyInput;
  DeserializationError e = deserializeJson(doc, f);
  if (e == DeserializationError::NoMemory) {
    markUnloaded(path);
    log_e("settings: %s couldn't be read for lack of memory: it won't be saved over until the radio restarts", path);
  }
  return e;
}

Read readText(const char* path, String& out) {
  out = "";
  if (!LittleFS.exists(path)) return Read::Missing;
  File f = LittleFS.open(path, "r");
  size_t n = f ? f.size() : 0;
  Scratch buf(512);
  bool ok = f && buf.ok() && out.reserve(n);
  for (size_t done = 0; ok && done < n;) {
    size_t k = f.read(buf.data(), std::min(buf.size(), n - done));
    ok = k > 0 && out.concat(buf.chars(), k);
    done += k;
  }
  if (ok) return Read::Ok;
  out = "";
  log_e("settings: %s couldn't be read (out of memory?)", path);
  return Read::Failed;
}

bool putFile(const String& path, const uint8_t* data, size_t n) { return writeWhole(LittleFS, path, data, n); }

bool fromCopy(const String& path) {
  fs::FS* x = storage::fsFor(storage::Where::Radio);
  return x && x->exists(COPY + path) && copyIfDifferent(*x, COPY + path, LittleFS, path) >= 0;
}

void begin() {
  copyLock = xSemaphoreCreateMutex();
  mem::mustStart(copyLock, "settings (lock)");
  Preferences p;
  p.begin("settings", false);
  String id = p.getString("id", "");
  uint16_t ver = p.getUShort("ver", 0);  // 0: never ran here (a fresh start, or a radio from before this)
  if (id.isEmpty()) {
    for (int i = 0; i < 4; i++) id += String(esp_random(), HEX);
    p.putString("id", id);
    writeMarker(id);
  } else if (String m; readMarker(m) && m != id) {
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
    log_event("settings: version %u (%s)", s.to, s.what);
    if (s.run) s.run();
    p.putUShort("ver", s.to);
  }
  p.putUShort("ver", VERSION);
  if (p.getString("fw", "") != FW_VERSION) p.putString("fw", FW_VERSION);
  noticeText = p.getString("notice", "");
  p.end();
  TimerHandle_t t = xTimerCreate("settingsCopy", pdMS_TO_TICKS(90 * 1000), pdTRUE, nullptr, copyTimer);
  mem::mustStart(t && xTimerStart(t, 0) == pdPASS, "settings (copy timer)");
  soonTimer = xTimerCreate("settingsSoon", pdMS_TO_TICKS(20 * 1000), pdFALSE, nullptr, soonTimerFired);  // started by a save
  mem::mustStart(soonTimer, "settings (copy soon timer)");
}

bool exportJson(JsonObject o) {
  bool ok = true;
  try {
    o["settingsVersion"] = VERSION;
    JsonObject nvsOut = o["nvs"].to<JsonObject>();
    std::set<std::string> spaces;
    for (auto& k : KEYS)
      if (k.keep == Keep::Backup) spaces.insert(k.ns);
    for (auto& ns : spaces) ok &= exportSpace(ns.c_str(), nvsOut);
    JsonObject js = o["json"].to<JsonObject>(), tx = o["text"].to<JsonObject>(), bin = o["b64"].to<JsonObject>();
    forFiles([](Keep k) { return k == Keep::Backup; }, [&](const String& path) {
      File f = LittleFS.open(path, "r");
      if (!f) return;
      size_t n = f.size();
      Scratch b(n);
      if (!b.ok() || (n && f.read(b.data(), n) != n)) {
        log_e("settings: %s couldn't be read for the backup", path.c_str());
        ok = false;
        return;
      }
      f.close();
      if (path.endsWith(".json")) {
        JsonDocument d;
        DeserializationError e = deserializeJson(d, b.chars(), n);
        if (e == DeserializationError::NoMemory) ok = false;
        if (!e) return (void)js[path].set(d.as<JsonVariantConst>());
      }
      String s;
      if (isText(b.data(), n)) tx[path] = JsonString(b.chars(), n);
      else if (toBase64(b.data(), n, s)) bin[path] = s;
      else ok = false;
    });
  } catch (const std::bad_alloc&) {
    ok = false;
  }
  if (!ok) log_e("settings: not enough memory to make the backup");
  return ok;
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
    const char* path = kv.key().c_str();
    if (!restorablePath(path) || (!certOk && !strncmp(path, "/tls/", 5))) put(path, nullptr, 0);  // says why, writes nothing
    else ok &= writeJsonWhole(path, kv.value());
  }
  for (JsonPairConst kv : tx) {
    if (!kv.value().is<const char*>()) {
      ok = false;
      continue;
    }
    JsonString s = kv.value().as<JsonString>();
    put(kv.key().c_str(), (const uint8_t*)s.c_str(), s.size());
  }
  for (JsonPairConst kv : bin) {
    std::unique_ptr<Scratch> b;
    size_t len;
    if (fromBase64(kv.value() | "", b, len)) put(kv.key().c_str(), b->data(), len);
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
