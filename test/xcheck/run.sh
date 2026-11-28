#!/bin/sh
# Checks the app's schedule rules (data/index.html) give the same answers as the firmware's
# (lib/core) on ~2 million cases. Needs g++ and node.
set -e
cd "$(dirname "$0")"
g++ -std=c++17 -O1 -I../../lib/core x.cpp ../../lib/core/*.cpp -o /tmp/xcheck
/tmp/xcheck > /tmp/xcheck_cpp.out
python3 -c "
s=open('../../data/index.html').read()
a=s.index('// ---------- schedule rules'); b=s.index(\"let stSaved = '', stRev = null;\")
open('rules.js','w').write(s[a:b]+'\nmodule.exports={parseDaySpec,winOn,resolveEibiDates,isoDate,dayNum,islamic,NO_DAY};')"
node x.js && mv js.out /tmp/xcheck_js.out && rm -f rules.js
diff /tmp/xcheck_cpp.out /tmp/xcheck_js.out && echo "App and firmware schedule rules agree"
