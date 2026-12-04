#!/usr/bin/env python3
"""Builds cloud/cf-setup.sh (one file to upload to CloudShell) from setup.sh.in and the edge files."""
import base64, os
here = os.path.dirname(os.path.abspath(__file__))
import shutil
shutil.copy(os.path.join(here, '..', '..', 'data', 'vis-plugins.js'), os.path.join(here, 'assets', 'vis-plugins.js.txt'))  # the display's visualizers
for _page in ['privacy.html', 'terms.html', 'voice-help.html']:  # the privacy notice, terms of use and Alexa/Google help
    shutil.copy(os.path.join(here, '..', '..', 'docs', _page), os.path.join(here, _page))

# The page the Worker wraps round the voice service's own pages (sign-in, Find My Radio): the homepage's
# header, footer and their styles, with links made absolute (those pages live on other subdomains).
def _voice_template():
    import re as _re
    home = open(os.path.join(here, 'home.html')).read()
    css = home[home.index('  /* site header and footer'):home.index('</style>')]
    hdr = home[home.index('<header class="site">'):home.index('</header>') + 9]
    nav = hdr[hdr.index('<nav>'):hdr.index('</nav>') + 6]
    nav = nav.replace(' aria-current="page"', '')
    mark = hdr[hdr.index('<a class="mark"'):hdr.index('</a>', hdr.index('<a class="mark"')) + 4]
    ftr = home[home.index('<footer class="site">'):home.index('</footer>') + 9]
    links = ''.join(_re.findall(r'\s*(<a href="[^"]*">[^<]*</a>)', ftr))
    absolute = lambda t: _re.sub(r'(href|src)="/', r'\1="https://shantyman.app/', t)
    nav, mark, links = absolute(nav), absolute(mark), absolute(links)
    privacy = ('<a href="https://shantyman.app/privacy" target="_blank" rel="noopener">Privacy</a>'
               '<a href="https://shantyman.app/terms" target="_blank" rel="noopener">Terms</a>')
    copy = '<span class="copy">' + _re.search(r'<span class="copy">([^<]*)</span>', ftr).group(1) + '</span>'
    root = home[home.index(':root {'):home.index('}', home.index(':root {')) + 1]
    return f"""<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>{{{{TITLE}}}}</title>{{{{HEAD}}}}<link rel="icon" type="image/png" href="https://shantyman.app/icon-64.png">
<style>
  {root}
  * {{ box-sizing: border-box; }}
  body {{ margin: 0; min-height: 100vh; display: flex; flex-direction: column; color: var(--rope); font: 16px/1.55 var(--sans); background: linear-gradient(180deg, var(--ink), var(--deep)); }}
  .wrap {{ width: min(1160px, 100% - 40px); margin: 0 auto; }}
  main {{ flex: 1; display: grid; place-items: center; padding: 12px 0 32px; }}
  form, div.box {{ background: rgba(255,255,255,.04); border: 1px solid rgba(233,223,201,.14); border-radius: 16px; padding: 26px; width: min(100%, 380px); }}
  h1 {{ font: 600 28px/1.15 var(--serif); color: var(--rope); margin: 0 0 8px; }}
  input, button {{ width: 100%; font: inherit; padding: 12px; border-radius: 10px; border: 1px solid rgba(233,223,201,.2); margin-top: 10px; }}
  input {{ background: var(--deep); color: var(--rope); }}
  input.code {{ font: 600 22px ui-monospace, monospace; letter-spacing: .15em; text-align: center; text-transform: uppercase; }}
  button {{ background: var(--glow); color: #1a1206; border: 0; font-weight: 600; cursor: pointer; }} button:hover {{ background: var(--glow2); }}
  a:focus-visible, button:focus-visible, input:focus-visible {{ outline: 2px solid var(--glow2); outline-offset: 2px; }}
  p {{ color: var(--mist); }} .err {{ color: #ff9a7a; }} details {{ margin-top: 12px; color: var(--mist); }} summary {{ cursor: pointer; }}
{css}</style></head>
<body><div class="wrap"><header class="site">{{{{MARK}}}}{{{{NAV}}}}</header></div>
<main><div class="wrap" style="display:grid;place-items:center">{{{{CONTENT}}}}</div></main>
<div class="wrap"><footer class="site">{{{{LINKS}}}}{copy}</footer></div></body></html>
""", {'MARK_SITE': mark, 'MARK_PLAIN': mark.replace('<a class="mark"', '<a target="_blank" rel="noopener" class="mark"'),
       'NAV_SITE': nav, 'LINKS_SITE': links, 'LINKS_PLAIN': privacy}
_tpl, _parts = _voice_template()
import json as _json
open(os.path.join(here, 'voice.html'), 'w').write(_tpl)
open(os.path.join(here, 'assets', 'voice-parts.json.txt'), 'w').write(_json.dumps(_parts))
parts = ["mkdir -p \"$WORK/assets\""]
for name in ['worker.mjs', 'home.html', 'privacy.html', 'terms.html', 'voice-help.html', 'room.html', 'screen.html', 'yours.html', 'voice.html', 'assets/voice-parts.json.txt', 'assets/room.js.txt', 'wrangler.toml', 'r2-cors.json', 'assets/home.js.txt', 'assets/vis-plugins.js.txt',
             'assets/mark-96.png.b64.txt', 'assets/mark-64.png.b64.txt', 'assets/mark-32.png.b64.txt', 'assets/apple-180.png.b64.txt']:
    b = base64.encodebytes(open(os.path.join(here, name), 'rb').read()).decode()
    parts.append(f"unpack {name} <<'B64'\n{b}B64")
src = open(os.path.join(here, 'setup.sh.in')).read().replace('@@FILES@@', '\n'.join(parts))
out = os.path.join(here, '..', 'cf-setup.sh')
open(out, 'w').write(src); os.chmod(out, 0o755)
print(out)
