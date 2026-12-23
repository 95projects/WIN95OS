#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# zeig.py test.html -> tmp/zeig_<name>.png  (links unsere Engine Test, Mitte unsere Engine Referenz, rechts Chromium Test)
import sys, os, re, io, subprocess, numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); import wpt as W
n = sys.argv[1]; p = os.path.join(W.WPT, n); t = W.lies(p)
z = W.aufloesen(p, re.search(r'<link\b[^>]*rel\s*=\s*["\']?(?:match|mismatch)["\']?[^>]*href\s*=\s*["\']([^"\']+)', t, re.I).group(1)) if re.search(r'<link\b[^>]*rel\s*=\s*["\']?(?:match|mismatch)["\']?[^>]*href', t, re.I) else None
if z is None:
    tags = re.findall(r'<link\b[^>]*rel\s*=\s*["\']?(?:match|mismatch)["\']?[^>]*>', t, re.I); z = W.aufloesen(p, re.search(r'href\s*=\s*["\']([^"\']+)', tags[0]).group(1))
def unser(f):
    h, s = W.vorbereiten(f); rc, px, e = W.harness(h, s, xml=W.ist_xml(f))
    if os.environ.get('LOG'): print(e[-2000:])
    return np.frombuffer(px, np.uint8).reshape(600, 800, 3)
a = unser(p); b = unser(z)
from playwright.sync_api import sync_playwright
srv = subprocess.Popen([sys.executable, '-m', 'http.server', '8778', '-d', W.WPT], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
import time; time.sleep(0.7)
with sync_playwright() as pw:
    br = pw.chromium.launch(args=['--force-device-scale-factor=1']); pg = br.new_page(viewport={'width': 800, 'height': 600})
    pg.goto('http://127.0.0.1:8778/' + n); pg.wait_for_timeout(200)
    c = np.array(Image.open(io.BytesIO(pg.screenshot())).convert('RGB')); br.close()
srv.terminate()
s = int(sys.argv[2]) if len(sys.argv) > 2 else 400
img = np.concatenate([a[:s, :s], np.full((s, 4, 3), 255, np.uint8) * 0 + 200, b[:s, :s], np.full((s, 4, 3), 200, np.uint8), c[:s, :s]], axis=1)
o = os.path.join(W.TMP, 'zeig_' + os.path.basename(n).split('.')[0] + '.png'); Image.fromarray(img.astype(np.uint8)).save(o); print(o)
