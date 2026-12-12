# PlatformIO dynamic build flag: prints -DFW_VERSION="...".
# CI sets SHANTYMAN_VERSION: a stable release's tag (v0.2.0) or a development build's number
# (dev.57, the commit count on main). A build made anywhere else is "dev.<count>+<commit>": the
# radio sees it as that development build, so it offers only newer ones (lib/core/extras.h).
import os
import subprocess


def git(*args):
    return subprocess.check_output(['git'] + list(args), stderr=subprocess.DEVNULL).decode().strip()


v = os.environ.get('SHANTYMAN_VERSION', '').strip()
if not v:
    try:
        v = 'dev.%s+%s' % (git('rev-list', '--count', 'HEAD'), git('rev-parse', '--short', 'HEAD'))
    except Exception:
        v = 'dev'
print('-DFW_VERSION=\\"%s\\"' % v)
