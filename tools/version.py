# PlatformIO dynamic build flag: prints -DFW_VERSION="...".
# Release builds set SHANTYMAN_VERSION (the git tag, e.g. v0.2.0); otherwise "dev-<commit>".
import os
import subprocess

v = os.environ.get('SHANTYMAN_VERSION', '').strip()
if not v:
    try:
        v = 'dev-' + subprocess.check_output(['git', 'rev-parse', '--short', 'HEAD'], stderr=subprocess.DEVNULL).decode().strip()
    except Exception:
        v = 'dev'
print('-DFW_VERSION=\\"%s\\"' % v)
