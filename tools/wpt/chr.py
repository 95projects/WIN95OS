#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Gegenprobe: dieselben Reftests in Chromium (Playwright). chr.py <art> [liste-datei|praefix] -> ergebnis_chr_<art>.json"""
import sys, os, json, re, subprocess, io
import numpy as np
from PIL import Image
from playwright.sync_api import sync_playwright
HIER = os.path.dirname(os.path.abspath(__file__)); WPT = os.path.join(HIER, 'wpt')
sys.path.insert(0, HIER); import wpt as W
art = sys.argv[1]; sel = sys.argv[2]
erg = json.load(open(os.path.join(HIER, 'ergebnis_%s.json' % art)))
if os.path.exists(sel): namen = [l.strip() for l in open(sel) if l.strip()]
else: namen = [k for k, v in erg.items() if k.startswith(sel) and v['s'] not in ('skip',)]
srv = subprocess.Popen([sys.executable, '-m', 'http.server', '8777', '-d', WPT], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
import time; time.sleep(1)
aus = os.path.join(HIER, 'ergebnis_chr_%s.json' % art)
res = json.load(open(aus)) if os.path.exists(aus) else {}
with sync_playwright() as p:
    b = p.chromium.launch(args=['--force-device-scale-factor=1', '--font-render-hinting=none'])
    pg = b.new_page(viewport={'width': 800, 'height': 600})
    def bild(rel):
        pg.goto('http://127.0.0.1:8777/' + rel); pg.wait_for_timeout(50)
        try: pg.wait_for_function("!document.documentElement.classList.contains('reftest-wait')", timeout=2000)
        except Exception: pass
        return np.array(Image.open(io.BytesIO(pg.screenshot())).convert('RGB')).astype(int)
    for i, n in enumerate(namen):
        try:
            if art == 'ref':
                t = W.lies(os.path.join(WPT, n)); md, tp = W.fuzzy(t)
                a = bild(n); ok = True
                for tag in re.findall(r'<link\b[^>]*rel\s*=\s*["\']?(?:match|mismatch)["\']?[^>]*>', t, re.I):
                    m = re.search(r'rel\s*=\s*["\']?(match|mismatch)', tag, re.I).group(1).lower()
                    z = W.aufloesen(os.path.join(WPT, n), re.search(r'href\s*=\s*["\']([^"\']+)', tag, re.I).group(1))
                    c = bild(os.path.relpath(z, WPT)); d = np.abs(a - c).max(axis=2)
                    gleich = int((d > md).sum()) <= tp
                    if (m == 'match') != gleich: ok = False
                res[n] = 'pass' if ok else 'fail'
            else:
                pg.goto('http://127.0.0.1:8777/' + n)
                r = pg.evaluate("""() => new Promise(res => { function f(){ if (window.__w95) res(window.__w95); else setTimeout(f, 100);} f(); setTimeout(()=>res(null), 8000); })""")
                res[n] = r
        except Exception as ex:
            res[n] = 'fehler ' + repr(ex)[:100]
        if i % 100 == 0: print('...', i, len(namen), flush=True); json.dump(res, open(aus, 'w'))
    b.close()
srv.terminate()
json.dump(res, open(aus, 'w'))
from collections import Counter
print(Counter(str(res[n])[:10] for n in namen))
