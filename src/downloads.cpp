#include "downloads.h"

#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFiClientSecure.h>
#include <mbedtls/sha256.h>

#include <atomic>
#include <deque>
#include <functional>
#include <vector>

#include "app_state.h"
#include "config.h"
#include "fw_update.h"
#include "netlink.h"
#include "pack_logic.h"
#include "storage.h"
#include "mem.h"

namespace downloads {
namespace {

constexpr size_t CATALOG_MAX = 256 * 1024;
constexpr uint32_t FILE_MAX = 16u << 20;  // one file
constexpr size_t PACKS_MAX = 100, FILES_MAX = 200;

struct CatFile {
  String path, sha;
  uint32_t bytes = 0;
};
struct CatPack {
  String id, kind, name, about, version;
  uint64_t bytes = 0;
  std::vector<CatFile> files;
};
struct Installed {
  String id, kind, name, version;
  uint64_t bytes = 0;
  storage::Where where = storage::Where::None;
};
enum class Op : uint8_t { Install, Remove };
struct Job {
  Op op;
  String id;
};

SemaphoreHandle_t lock;
struct Guard {
  Guard() { xSemaphoreTakeRecursive(lock, portMAX_DELAY); }
  ~Guard() { xSemaphoreGiveRecursive(lock); }
};

String library;  // ends in "/"
std::vector<CatPack> catalog;
bool checked = false;
volatile bool checking = false;
String catErr;
std::vector<Installed> installed;
bool scanned = false;
uint32_t scannedFor = 0;
std::deque<Job> queue;
String jobId, jobName;
std::atomic<uint32_t> jobDone{0}, jobTotal{0};
volatile bool cancelReq = false, wantRefresh = false;
String message;
TaskHandle_t worker = nullptr;
uint32_t lastTick = 0;

// ---------------------------------------------------------------- helpers
String human(uint64_t n) {
  if (n >= 1000000000ull) return String((double)n / 1e9, 1) + " GB";
  if (n >= 1000000ull) return String((double)n / 1e6, 1) + " MB";
  return String((uint32_t)((n + 999) / 1000)) + " KB";
}

String hex(const uint8_t* b, size_t n) {
  static const char* d = "0123456789abcdef";
  String s;
  s.reserve(n * 2);
  for (size_t i = 0; i < n; i++) {
    s += d[b[i] >> 4];
    s += d[b[i] & 15];
  }
  return s;
}

String fileSha(File& f) {
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  Scratch buf(1024);
  if (!buf.ok()) return mbedtls_sha256_free(&c), String();  // no hash: it won't match, so it's fetched again
  for (size_t n; (n = f.read(buf.data(), buf.size())) > 0;) mbedtls_sha256_update(&c, buf.data(), n);
  uint8_t sum[32];
  mbedtls_sha256_finish(&c, sum);
  mbedtls_sha256_free(&c);
  return hex(sum, 32);
}

void setMessage(const String& m) {
  Guard g;
  message = m;
}

void tick() {  // progress for the app, a couple of times a second
  uint32_t now = millis();
  if (now - lastTick < 500) return;
  lastTick = now;
  touchState(false);
}

const Installed* findInstalled(const String& id) {
  for (auto& x : installed)
    if (x.id == id) return &x;
  return nullptr;
}

const CatPack* findPack(const String& id) {
  for (auto& p : catalog)
    if (p.id == id) return &p;
  return nullptr;
}

bool readPackJson(fs::FS& f, const String& path, Installed& x) {
  File in = f.open(path, "r");
  if (!in || in.size() > 4096) return false;
  JsonDocument d;
  bool ok = !deserializeJson(d, in);
  in.close();
  if (!ok) return false;
  x.id = d["id"] | "";
  x.kind = d["kind"] | "";
  x.name = d["name"] | "";
  x.version = d["version"] | "";
  x.bytes = d["bytes"] | 0ull;
  return x.name.length() > 0;
}

// What's installed, from each place's pack folders (cached until a place comes or goes).
void scan() {
  uint32_t c = storage::changes();
  if (scanned && c == scannedFor) return;
  installed.clear();
  storage::each([](storage::Where w, fs::FS& f) {
    for (const char* kind : {"voice"}) {
      const char* folder = shantyman::packFolder(kind);
      File dir = f.open(folder);
      if (!dir || !dir.isDirectory()) continue;
      for (File e = dir.openNextFile(); e; e = dir.openNextFile()) {
        bool isDir = e.isDirectory();
        String id = e.name();
        e.close();
        if (!isDir || !shantyman::packIdOk(id.c_str()) || findInstalled(id)) continue;  // the card's wins
        Installed x;
        if (readPackJson(f, String(folder) + "/" + id + "/pack.json", x) && x.id == id && x.kind == kind) {
          x.where = w;
          installed.push_back(x);
        }
      }
    }
  });
  scanned = true;
  scannedFor = c;
}

// The response body, a piece at a time, to a function that keeps it (false stops the download).
class Sink : public Stream {
 public:
  explicit Sink(std::function<bool(const uint8_t*, size_t)> fn) : fn_(std::move(fn)) {}
  size_t write(const uint8_t* b, size_t n) override { return fn_(b, n) ? n : 0; }
  size_t write(uint8_t c) override { return write(&c, 1); }
  int available() override { return 0; }
  int read() override { return -1; }
  int peek() override { return -1; }

 private:
  std::function<bool(const uint8_t*, size_t)> fn_;
};

// HTTPS only (the address was checked), the certificate checked against the radio's CA bundle, no
// redirects (a library serves its files itself).
bool httpGet(const String& url, Sink& sink, String& err) {
  if (!netlink::up()) return err = "The radio isn't online", false;
  WiFiClientSecure tls;
  tls.setCACertBundle(fwupdate::caBundle(), fwupdate::caBundleLen());
  HTTPClient http;
  http.setUserAgent("ShantymanRadio/" FW_VERSION);
  http.setConnectTimeout(10000);
  http.setTimeout(20000);
  http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
  if (!http.begin(tls, url)) return err = "Couldn't reach the library", false;
  int code = http.GET();
  if (code != 200) {
    err = code < 0 ? "Couldn't reach the library (" + HTTPClient::errorToString(code) + ")"
                   : "The library said " + String(code) + " for " + url.substring(library.length());
    http.end();
    return false;
  }
  int n = http.writeToStream(&sink);
  http.end();
  if (n < 0) return err = "The download stopped part way (" + HTTPClient::errorToString(n) + ")", false;
  return true;
}

// ---------------------------------------------------------------- the catalog
void doRefresh() {
  String lib, err, body;
  {
    Guard g;
    lib = library;
  }
  checking = true;
  touchState(false);
  Sink s([&](const uint8_t* b, size_t n) {
    if (body.length() + n > CATALOG_MAX) return false;
    body.concat((const char*)b, n);
    return true;
  });
  std::vector<CatPack> list;
  if (httpGet(lib + "index.json", s, err)) {
    JsonDocument d;
    if (deserializeJson(d, body)) err = "The library's catalog isn't readable";
    else if ((d["version"] | 0) != 1) err = "The library's catalog is a newer kind: update the radio first";
    for (JsonObject p : d["packs"].as<JsonArray>()) {
      if (!err.isEmpty() || list.size() >= PACKS_MAX) break;
      CatPack c;
      c.id = p["id"] | "";
      c.kind = p["kind"] | "";
      c.name = String(p["name"] | "").substring(0, 60);
      c.about = String(p["about"] | "").substring(0, 200);
      c.version = String(p["version"] | "").substring(0, 20);
      if (!shantyman::packIdOk(c.id.c_str()) || c.name.isEmpty() || c.kind.length() > 20) continue;
      bool ok = true;
      std::vector<String> names;
      for (JsonObject f : p["files"].as<JsonArray>()) {
        CatFile x;
        x.path = f["path"] | "";
        x.sha = f["sha256"] | "";
        x.sha.toLowerCase();
        x.bytes = f["bytes"] | 0u;
        String base = shantyman::pathBaseName(x.path.c_str()).c_str();
        bool dup = false;
        for (auto& n : names) dup |= n.equalsIgnoreCase(base);  // FAT names ignore case
        if (dup || !shantyman::packPathOk(x.path.c_str()) || !x.bytes || x.bytes > FILE_MAX ||
            !shantyman::sha256HexOk(x.sha.c_str()) || base == "pack.json" || c.files.size() >= FILES_MAX) {
          ok = false;
          break;
        }
        names.push_back(base);
        c.bytes += x.bytes;
        c.files.push_back(std::move(x));
      }
      if (ok && !c.files.empty()) list.push_back(std::move(c));
    }
  }
  {
    Guard g;
    if (lib == library) {  // not changed meanwhile
      if (err.isEmpty()) catalog = std::move(list);
      checked = err.isEmpty() || checked;
      catErr = err;
    }
  }
  checking = false;
  touchState(false);
}

// ---------------------------------------------------------------- installing and removing
bool downloadFile(fs::FS& f, const char* where, const String& url, const String& dest, uint32_t bytes, const String& sha,
                  String& err) {
  String part = dest + ".part";
  f.remove(part);
  File out = f.open(part, "w");  // settings: elsewhere (the downloads space or the SD card: updates never touch it)
  if (!out) return err = String("Couldn't write to ") + where, false;
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  uint32_t got = 0;
  bool writeFail = false;
  Sink s([&](const uint8_t* b, size_t n) {
    if (cancelReq || got + n > bytes) return false;
    if (out.write(b, n) != n) {
      writeFail = true;
      return false;
    }
    mbedtls_sha256_update(&c, b, n);
    got += n;
    jobDone += n;
    tick();
    return true;
  });
  bool ok = httpGet(url, s, err);
  out.close();
  uint8_t sum[32];
  mbedtls_sha256_finish(&c, sum);
  mbedtls_sha256_free(&c);
  String file = url.substring(url.lastIndexOf('/') + 1);
  if (cancelReq) ok = false, err = "Stopped";
  else if (writeFail) ok = false, err = String("Couldn't write to ") + where + " (full, or the card was taken out?)";
  else if (ok && got != bytes) ok = false, err = file + " came back the wrong size";
  else if (ok && hex(sum, 32) != sha) ok = false, err = file + " didn't match its checksum";
  if (!ok) {
    f.remove(part);
    return false;
  }
  f.remove(dest);
  if (!f.rename(part, dest)) {
    f.remove(part);
    return err = "Couldn't save " + file, false;
  }
  return true;
}

void removeDir(fs::FS& f, const String& dir) {
  std::vector<String> files;
  File d = f.open(dir);
  for (File e = d ? d.openNextFile() : File(); e; e = d.openNextFile()) {
    if (!e.isDirectory()) files.push_back(dir + "/" + e.name());
    e.close();
  }
  d.close();
  for (auto& p : files) f.remove(p);
  f.rmdir(dir);
}

void doInstall(const String& id) {
  CatPack p;
  String lib;
  storage::Where where;
  {
    Guard g;
    const CatPack* c = findPack(id);
    if (!c) return void(message = "That pack isn't in the library any more");
    p = *c;
    lib = library;
    scan();
    const Installed* x = findInstalled(id);
    where = x ? x->where : storage::target();  // an update stays where it is
  }
  const char* folder = shantyman::packFolder(p.kind.c_str());
  if (!*folder) return setMessage(p.name + " needs a newer firmware");
  fs::FS* f = storage::fsFor(where);
  if (!f) return setMessage("There's no room for downloads: fit an SD card");
  const char* label = storage::label(where);
  String dir = String(folder) + "/" + id;
  // Files already there (an update, or a download that stopped part way) aren't fetched again.
  std::vector<bool> have(p.files.size());
  uint64_t need = 0;
  for (size_t i = 0; i < p.files.size(); i++) {
    File x = f->open(dir + "/" + shantyman::pathBaseName(p.files[i].path.c_str()).c_str(), "r");
    have[i] = x && !x.isDirectory() && x.size() == p.files[i].bytes && fileSha(x) == p.files[i].sha;
    if (!have[i]) need += p.files[i].bytes;
  }
  int64_t room = storage::freeBytes(where);
  if (room >= 0 && (uint64_t)room < need + 64 * 1024)
    return setMessage("Not enough room on " + String(label) + ": " + p.name + " needs " + human(need) + ", " + human(room) +
                      " is free");
  bool fresh = !f->exists(dir);
  f->mkdir(folder);
  f->mkdir(dir);
  {
    Guard g;
    jobId = id;
    jobName = p.name;
    jobDone = 0;
    jobTotal = (uint32_t)std::min<uint64_t>(need, UINT32_MAX);
    message = "";
  }
  touchState(false);
  String err;
  bool ok = true;
  for (size_t i = 0; ok && i < p.files.size(); i++) {
    if (have[i]) continue;
    const CatFile& x = p.files[i];
    ok = downloadFile(*f, label, lib + x.path, dir + "/" + shantyman::pathBaseName(x.path.c_str()).c_str(), x.bytes, x.sha, err);
  }
  if (ok) {
    // Files an older version had that this one doesn't: gone.
    std::vector<String> stale;
    File d = f->open(dir);
    for (File e = d ? d.openNextFile() : File(); e; e = d.openNextFile()) {
      String n = e.name();
      bool keep = e.isDirectory() || n == "pack.json";
      for (auto& x : p.files) keep |= n.equalsIgnoreCase(shantyman::pathBaseName(x.path.c_str()).c_str());
      e.close();
      if (!keep) stale.push_back(dir + "/" + n);
    }
    d.close();
    for (auto& s : stale) f->remove(s);
    // Written last: a pack without it isn't installed.
    JsonDocument j;
    j["id"] = p.id;
    j["kind"] = p.kind;
    j["name"] = p.name;
    j["version"] = p.version;
    j["bytes"] = p.bytes;
    File out = f->open(dir + "/pack.json", "w");  // settings: elsewhere (the downloads space or the SD card)
    ok = out && !j.overflowed() && serializeJson(j, out) == measureJson(j);
    out.close();
    if (!ok) err = String("Couldn't write to ") + label;
  }
  if (!ok && fresh) removeDir(*f, dir);
  storage::spaceChanged(where);
  {
    Guard g;
    jobId = "";
    scanned = false;
    message = ok ? p.name + " is ready, on " + label : err == "Stopped" ? String("Stopped") : p.name + ": " + err;
  }
  touchState(false);
}

void doRemove(const String& id) {
  Installed x;
  {
    Guard g;
    scan();
    const Installed* i = findInstalled(id);
    if (!i) return;
    x = *i;
  }
  fs::FS* f = storage::fsFor(x.where);
  const char* folder = shantyman::packFolder(x.kind.c_str());
  if (f && *folder) {
    String dir = String(folder) + "/" + id;
    f->remove(dir + "/pack.json");  // first: a half-removed pack doesn't count as installed
    removeDir(*f, dir);
    storage::spaceChanged(x.where);
  }
  {
    Guard g;
    scanned = false;
    message = x.name + " removed";
  }
  touchState(false);
}

void workerTask(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    for (;;) {
      if (wantRefresh) {
        wantRefresh = false;
        doRefresh();
      }
      Job j;
      {
        Guard g;
        if (queue.empty()) break;
        j = queue.front();
        queue.pop_front();
        cancelReq = false;
      }
      if (j.op == Op::Install) doInstall(j.id);
      else doRemove(j.id);
    }
  }
}

void wake() {
  if (worker) xTaskNotifyGive(worker);
}

}  // namespace

void begin() {
  lock = xSemaphoreCreateRecursiveMutex();
  mem::mustStart(lock, "downloads (lock)");
  Preferences prefs;
  prefs.begin("downloads", true);
  library = shantyman::normalizeLibraryUrl(prefs.getString("lib", "").c_str()).c_str();
  prefs.end();
  if (library.isEmpty()) library = AUDIO_LIBRARY_URL;
  if (xTaskCreatePinnedToCore(workerTask, "downloads", 10240, nullptr, 1, &worker, 0) != pdPASS) worker = nullptr;
}

void refresh() {
  wantRefresh = true;
  wake();
}

bool install(const char* id) {
  Guard g;
  if (!findPack(id)) return false;
  for (auto& j : queue)
    if (j.id == id) return true;
  if (jobId == id) return true;
  queue.push_back({Op::Install, id});
  message = "";
  wake();
  touchState(false);
  return true;
}

bool remove(const char* id) {
  Guard g;
  scan();
  if (!findInstalled(id)) return false;
  queue.push_back({Op::Remove, id});
  wake();
  return true;
}

void cancel() {
  Guard g;
  queue.clear();
  cancelReq = true;
}

bool setLibrary(const char* url) {
  String lib = *url ? String(shantyman::normalizeLibraryUrl(url).c_str()) : String(AUDIO_LIBRARY_URL);
  if (lib.isEmpty()) {
    setMessage("That address won't do: it needs https:// and a site name (port 443 only)");
    touchState(false);
    return false;
  }
  {
    Guard g;
    if (lib == library) return true;
    library = lib;
    catalog.clear();
    checked = false;
    catErr = "";
  }
  Preferences prefs;
  prefs.begin("downloads", false);
  if (lib == AUDIO_LIBRARY_URL) prefs.remove("lib");
  else prefs.putString("lib", lib);
  prefs.end();
  refresh();
  return true;
}

bool hasVoice(const char* id) {
  Guard g;
  scan();
  const Installed* x = findInstalled(id);
  return x && x->kind == "voice";
}

fs::FS* voiceClip(const char* voice, const char* clip, String& path, const char* ext) {
  storage::Where w;
  {
    Guard g;
    scan();
    const Installed* x = findInstalled(voice);
    if (!x || x->kind != "voice") return nullptr;
    w = x->where;
  }
  fs::FS* f = storage::fsFor(w);
  path = String("/voices/") + voice + "/" + clip + ext;
  return f && f->exists(path) ? f : nullptr;
}

void addVoices(JsonArray a) {
  Guard g;
  scan();
  for (auto& x : installed) {
    if (x.kind != "voice") continue;
    JsonObject o = a.add<JsonObject>();
    o["id"] = x.id;
    o["name"] = x.name;
    o["downloaded"] = true;
  }
}

void addStatus(JsonObject o) {
  storage::addStatus(o["storage"].to<JsonObject>());
  Guard g;
  scan();
  o["library"] = library;
  o["libraryDefault"] = AUDIO_LIBRARY_URL;
  o["checked"] = checked;
  o["checking"] = (bool)checking;
  if (catErr.length()) o["error"] = catErr;
  o["message"] = message;
  JsonArray packs = o["packs"].to<JsonArray>();
  for (auto& p : catalog) {
    JsonObject x = packs.add<JsonObject>();
    x["id"] = p.id;
    x["kind"] = p.kind;
    x["name"] = p.name;
    if (p.about.length()) x["about"] = p.about;
    x["bytes"] = p.bytes;
    x["supported"] = *shantyman::packFolder(p.kind.c_str()) != 0;
    if (const Installed* i = findInstalled(p.id)) {
      x["where"] = storage::name(i->where);
      x["update"] = i->version != p.version;
    }
    bool queued = false;
    for (auto& j : queue) queued |= j.id == p.id;
    if (queued) x["queued"] = true;
  }
  for (auto& i : installed) {  // installed but not in the catalog (not read yet, or taken off it)
    if (findPack(i.id)) continue;
    JsonObject x = packs.add<JsonObject>();
    x["id"] = i.id;
    x["kind"] = i.kind;
    x["name"] = i.name;
    x["bytes"] = i.bytes;
    x["supported"] = true;
    x["where"] = storage::name(i.where);
  }
  if (jobId.length()) {
    JsonObject j = o["job"].to<JsonObject>();
    j["id"] = jobId;
    j["name"] = jobName;
    j["done"] = (uint32_t)jobDone;
    j["total"] = (uint32_t)jobTotal;
  }
}

}  // namespace downloads
