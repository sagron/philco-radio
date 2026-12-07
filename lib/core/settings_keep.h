#pragma once
// Which class a saved setting or file is in (settings_registry.h): the backup, the updates' "keep
// your files" step and the radio's own copy all ask here (src/settings.cpp). Host-tested.
#include "settings_registry.h"

namespace settings {

// A registry key against a saved one: "%d" is one or more digits, "%s" one or more letters or
// digits, "*" alone is anything; everything else as it is ("%sOn" matches "backOn" and "z2On").
bool keyMatches(const char* pattern, const char* key);

// An exact entry wins over a pattern; a key or file that isn't listed is Drop.
Keep keyKeep(const char* ns, const char* key);
Keep pathKeep(const char* path);  // a folder entry covers the files directly in it

// True if the namespace has any Backup key (a backup may only write to those).
bool backupSpace(const char* ns);

// A path a backup file may write: a Backup file, with nothing odd in it ("..", "//", "\").
bool restorablePath(const char* path);

}  // namespace settings
