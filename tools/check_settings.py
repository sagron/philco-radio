#!/usr/bin/env python3
"""Fails if the firmware saves a setting or writes a file that lib/core/settings_registry.h doesn't list.

Every saved setting (NVS: a namespace and a key) and every file written on the radio's file system
must be classified there as Backup (in the backup file and kept across updates), Carry (kept across
updates, not in the backup file) or Drop (safe to lose), with a reason for the last two. The backup,
restore and the updates' "keep your files" step all work from that list, so a setting that isn't on
it would be lost without anyone noticing; this check stops that at build time.

  python3 tools/check_settings.py          # from the repo root; exit status 1 lists what's missing

What it finds in src/ (the haptic knobs' own firmware, src/knob, is left out):
  - Preferences namespaces (p.begin("ns", ...)) and nvs_open("ns", ...);
  - keys given to a Preferences object as a string literal (put*, get*, remove, isKey);
  - keys made with snprintf into a buffer that's then given to a Preferences object: the format
    string ("khz%d", "%sOn") must be listed as it is;
  - files opened for writing on LittleFS, and LittleFS.rename targets (".tmp" is ignored), with
    the path a literal or a constant in the same file;
  - files saved with settings::saveJson() or settings::saveFile() (src/settings.h), in any file:
    the path is checked the same way;
  - anything else (a key or path worked out at run time, a write to another file system) needs a
    "// settings: ..." note on the same line or the line above: a registry path such as
    /announce/custom/, "elsewhere" (not the settings partition: downloads, the SD card) with a reason,
    or "callers of name()", which checks the literal first argument of every call to name() instead.
"""
import os, re, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, 'src')
REGISTRY = os.path.join(ROOT, 'lib', 'core', 'settings_registry.h')

STR = r'"((?:[^"\\]|\\.)*)"'
KEEP = r'Keep::(Backup|Carry|Drop)'
# Functions that save a settings file, called from every file: their first argument is the path.
SAVERS = ('saveJson', 'saveFile')


def block(text, name):
    m = re.search(name + r'\[\]\s*=\s*\{(.*?)\n\};', text, re.S)
    if not m:
        sys.exit(f'{REGISTRY}: no {name}[] list')
    return m.group(1)


def load_registry():
    text = open(REGISTRY, encoding='utf-8').read()
    keys, files, problems = {}, {}, []
    for m in re.finditer(r'\{\s*' + STR + r'\s*,\s*' + STR + r'\s*,\s*' + KEEP + r'\s*,\s*' + STR + r'\s*\}', block(text, 'KEYS')):
        ns, key, keep, why = m.groups()
        if (ns, key) in keys:
            problems.append(f'registry: {ns}/{key} is listed twice')
        keys[(ns, key)] = keep
        if keep != 'Backup' and not why.strip():
            problems.append(f'registry: {ns}/{key} is {keep}: say why')
    for m in re.finditer(r'\{\s*' + STR + r'\s*,\s*' + KEEP + r'\s*,\s*' + STR + r'\s*\}', block(text, 'FILES')):
        path, keep, why = m.groups()
        if not path.startswith('/'):
            problems.append(f'registry: file {path!r} must start with /')
        if path in files:
            problems.append(f'registry: {path} is listed twice')
        files[path] = keep
        if keep != 'Backup' and not why.strip():
            problems.append(f'registry: {path} is {keep}: say why')
    return keys, files, problems


def sources():
    for dirpath, dirs, names in os.walk(SRC):
        if os.path.relpath(dirpath, SRC).replace('\\', '/').split('/')[0] == 'knob':
            continue
        for n in names:
            p = os.path.join(dirpath, n)
            if n.endswith(('.cpp', '.h')) and os.path.abspath(p) != os.path.abspath(REGISTRY):
                yield p


def note(lines, i):
    """The '// settings: ...' note for line i: on that line, or on a line of its own above it that
    starts the block line i is in (the note covers the lines below it, to the end of that block)."""
    m = re.search(r'//\s*settings:\s*(.*)$', lines[i])
    if m:
        return m.group(1).strip()
    ind = lambda s: len(s) - len(s.lstrip())
    cur = ind(lines[i])
    for j in range(i - 1, max(-1, i - 60), -1):
        s = lines[j]
        if not s.strip():
            continue
        m = re.match(r'\s*//\s*settings:\s*(.*)$', s)
        if m and ind(s) <= cur:
            return m.group(1).strip()
        if ind(s) == 0:
            return None  # the start of the function: no note
        cur = min(cur, ind(s))
    return None


def path_covered(path, files):
    path = path[:-4] if path.endswith('.tmp') else path
    return path in files or any(f.endswith('/') and path.startswith(f) for f in files)


def main():
    keys, files, problems = load_registry()
    namespaces = {ns for ns, _ in keys}
    used_keys, used_files = set(), set()

    def check_key(where, file_ns, key):
        hits = [ns for ns in file_ns if (ns, key) in keys]
        if hits:
            used_keys.update((ns, key) for ns in hits)
        elif any((ns, '*') in keys for ns in file_ns):
            used_keys.update((ns, '*') for ns in file_ns if (ns, '*') in keys)
        else:
            problems.append(f'{where}: setting "{key}" (namespace {", ".join(sorted(file_ns)) or "?"}) isn\'t in lib/core/settings_registry.h')

    def check_path(where, path):
        if not path_covered(path, files):
            problems.append(f'{where}: file {path} isn\'t in lib/core/settings_registry.h')
        else:
            p = path[:-4] if path.endswith('.tmp') else path
            used_files.update(f for f in files if f == p or (f.endswith('/') and p.startswith(f)))

    for src in sources():
        rel = os.path.relpath(src, ROOT).replace('\\', '/')
        text = open(src, encoding='utf-8', errors='replace').read()
        lines = text.split('\n')
        prefs_vars = set(re.findall(r'\bPreferences\s+(\w+)\s*[;(]', text))
        file_ns = set()
        for m in re.finditer(r'\b(\w+)\.begin\(\s*' + STR + r'\s*,', text):
            if m.group(1) in prefs_vars:
                file_ns.add(m.group(2))
        for m in re.finditer(r'\bnvs_(?:open|entry_find)\((?:\s*NVS_DEFAULT_PART_NAME\s*,)?\s*' + STR, text):
            file_ns.add(m.group(1))
        used_keys.update((ns, '*') for ns in file_ns if (ns, '*') in keys)
        for ns in sorted(file_ns):
            if ns not in namespaces:
                problems.append(f'{rel}: namespace "{ns}" isn\'t in lib/core/settings_registry.h')
        # snprintf'd key buffers: buffer name -> format strings
        formats = {}
        for m in re.finditer(r'snprintf\(\s*(\w+)\s*,\s*sizeof\s*\(?\s*\w+\s*\)?\s*,\s*' + STR, text):
            formats.setdefault(m.group(1), []).append(m.group(2))
        callers = set(SAVERS)  # helper functions whose literal first arguments are keys or paths
        for i, line in enumerate(lines):
            where = f'{rel}:{i + 1}'
            n = note(lines, i)
            if n and n.startswith('callers of '):
                callers.add(re.sub(r'\W', '', n[len('callers of '):].split('(')[0]))
            # Preferences calls
            for m in re.finditer(r'\b(\w+)\.(put\w*|get\w*|remove|isKey)\(\s*([^,)]*)', line):
                var, fn, arg = m.groups()
                if var not in prefs_vars:
                    continue
                arg = arg.strip()
                lit = re.fullmatch(STR, arg)
                if lit:
                    check_key(where, file_ns, lit.group(1))
                elif arg in formats:
                    for fmt in formats[arg]:
                        check_key(where, file_ns, fmt)
                elif not n:
                    problems.append(f'{where}: setting key {arg} is worked out at run time: add a "// settings: ..." note')
            for m in re.finditer(r'\bnvs_set_\w+\(\s*\w+\s*,\s*([^,]+),', line):
                arg = m.group(1).strip()
                lit = re.fullmatch(STR, arg)
                if lit:
                    check_key(where, file_ns, lit.group(1))
                elif not n:
                    problems.append(f'{where}: setting key {arg} is worked out at run time: add a "// settings: ..." note')
            # file writes
            writes = [(m.group(1), m.group(2)) for m in re.finditer(r'\b(\w+)(?:\.|->)open\(\s*(.+?)\s*,\s*"(?:w|a|w\+|r\+|a\+)"', line)]
            writes += [('LittleFS', m.group(1)) for m in re.finditer(r'\bLittleFS\.rename\(\s*.+?\s*,\s*(.+?)\s*\)\s*;', line)]
            for obj, arg in writes:
                lit = re.fullmatch(STR, arg)
                const = re.fullmatch(r'[A-Z][A-Z0-9_]*', arg)  # FILE_PATH = "/x.json" in the same file
                if lit:
                    path = lit.group(1)
                elif const and re.search(r'\b' + arg + r'\s*=\s*' + STR, text):
                    path = re.search(r'\b' + arg + r'\s*=\s*' + STR, text).group(1)
                else:
                    path = None
                if obj != 'LittleFS':
                    if not n:
                        problems.append(f'{where}: a file is written with {obj}: add "// settings: elsewhere (why)" if it isn\'t the settings partition')
                    continue
                if path is not None:
                    check_path(where, path)
                elif not n:
                    problems.append(f'{where}: a file path is worked out at run time: add a "// settings: /its/folder/" note')
                elif n.startswith('/'):
                    check_path(where, n.split()[0])
        for fn in sorted(callers):
            for m in re.finditer(r'(?<![\w.:>])(?:settings::)?' + fn + r'\(\s*([^,)]+)', text):
                arg = m.group(1).strip()
                i = text[:m.start()].count('\n')
                head = lines[i][:lines[i].find(fn + '(')].strip()
                head = re.sub(r'(?:\w+::)+$', '', head).strip()  # settings::saveJson( is a call, not a definition
                if re.fullmatch(r'(?:static\s+|inline\s+)*[\w:<>]+[\s*&]*', head) and head not in ('return', 'else', ''):
                    continue  # the definition itself: a return type before the name
                where = f'{rel}:{i + 1}'
                lit = re.fullmatch(STR, arg)
                const = re.fullmatch(r'[A-Z][A-Z0-9_]*', arg)  # FILE_PATH = "/x.json" in the same file
                if not lit and const:
                    lit = re.search(r'\b' + arg + r'\s*=\s*' + STR, text)
                if lit:
                    (check_path if lit.group(1).startswith('/') else lambda w, k: check_key(w, file_ns, k))(where, lit.group(1))
                else:
                    n = note(lines, i)
                    if not n:
                        problems.append(f'{where}: {fn}() is given {arg}, worked out at run time: add a "// settings: ..." note')
                    elif n.startswith('/'):
                        check_path(where, n.split()[0])

    stale = sorted(f'{ns}/{k}' for ns, k in keys if (ns, k) not in used_keys) + sorted(f for f in files if f not in used_files)
    if stale:
        print('Listed in lib/core/settings_registry.h but not found in the code (fine for keys only older builds wrote; '
              'otherwise take them out): ' + ', '.join(stale))
    if problems:
        print('\n'.join(problems))
        print(f'\n{len(problems)} problem(s). Every saved setting and file must be in lib/core/settings_registry.h '
              '(Backup, Carry or Drop): see docs/SETTINGS.md.')
        return 1
    print(f'Settings check: {len(keys)} settings and {len(files)} file entries; everything the firmware saves is classified.')
    return 0


if __name__ == '__main__':
    sys.exit(main())
