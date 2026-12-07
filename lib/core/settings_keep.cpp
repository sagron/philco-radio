#include "settings_keep.h"

#include <cctype>
#include <cstring>

namespace settings {

bool keyMatches(const char* pat, const char* key) {
  if (!strcmp(pat, "*")) return true;
  while (*pat) {
    if (pat[0] == '%' && (pat[1] == 'd' || pat[1] == 's')) {
      bool digits = pat[1] == 'd';
      auto ok = [&](char c) { return digits ? isdigit((unsigned char)c) : isalnum((unsigned char)c); };
      pat += 2;
      if (!ok(*key)) return false;
      for (const char* k = key + 1;; k++) {  // as short as will do, so "%sOn" matches "backOn"
        if (keyMatches(pat, k)) return true;
        if (!ok(*k)) return false;
      }
    }
    if (*pat != *key) return false;
    pat++, key++;
  }
  return !*key;
}

static bool isPattern(const char* k) { return strchr(k, '%') || !strcmp(k, "*"); }

Keep keyKeep(const char* ns, const char* key) {
  for (auto& k : KEYS)
    if (!strcmp(k.ns, ns) && !strcmp(k.key, key)) return k.keep;
  for (auto& k : KEYS)
    if (!strcmp(k.ns, ns) && isPattern(k.key) && keyMatches(k.key, key)) return k.keep;
  return Keep::Drop;
}

Keep pathKeep(const char* path) {
  for (auto& p : FILES) {
    size_t n = strlen(p.path);
    bool folder = p.path[n - 1] == '/';
    if (folder ? !strncmp(p.path, path, n) && path[n] && !strchr(path + n, '/') : !strcmp(p.path, path)) return p.keep;
  }
  return Keep::Drop;
}

bool backupSpace(const char* ns) {
  for (auto& k : KEYS)
    if (!strcmp(k.ns, ns) && k.keep == Keep::Backup) return true;
  return false;
}

bool restorablePath(const char* p) {
  return p && p[0] == '/' && !strstr(p, "..") && !strstr(p, "//") && !strchr(p, '\\') && pathKeep(p) == Keep::Backup;
}

}  // namespace settings
