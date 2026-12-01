#!/usr/bin/env python3
"""Builds cloud/cf-setup.sh (one file to upload to CloudShell) from setup.sh.in and the edge files."""
import base64, os
here = os.path.dirname(os.path.abspath(__file__))
import shutil
shutil.copy(os.path.join(here, '..', '..', 'data', 'vis-plugins.js'), os.path.join(here, 'assets', 'vis-plugins.js.txt'))  # the display's visualizers
shutil.copy(os.path.join(here, '..', '..', 'docs', 'privacy.html'), os.path.join(here, 'privacy.html'))  # the privacy notice
parts = ["mkdir -p \"$WORK/assets\""]
for name in ['worker.mjs', 'home.html', 'privacy.html', 'room.html', 'screen.html', 'build.html', 'assets/room.js.txt', 'wrangler.toml', 'r2-cors.json', 'assets/home.js.txt', 'assets/vis-plugins.js.txt',
             'assets/mark-96.png.b64.txt', 'assets/mark-64.png.b64.txt', 'assets/mark-32.png.b64.txt', 'assets/apple-180.png.b64.txt']:
    b = base64.encodebytes(open(os.path.join(here, name), 'rb').read()).decode()
    parts.append(f"unpack {name} <<'B64'\n{b}B64")
src = open(os.path.join(here, 'setup.sh.in')).read().replace('@@FILES@@', '\n'.join(parts))
out = os.path.join(here, '..', 'cf-setup.sh')
open(out, 'w').write(src); os.chmod(out, 0o755)
print(out)
