#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Vergleicht die Host-Ausgabe (build/canvastest/<name>.png) mit Chromium (Playwright). Aufruf: vergleich.py pages/c2.html [breite hoehe]
import sys, os, subprocess, numpy as np
from PIL import Image
from playwright.sync_api import sync_playwright
d = os.path.dirname(os.path.abspath(__file__)); root = os.path.abspath(os.path.join(d, '../..'))
page = os.path.abspath(sys.argv[1]); W = int(sys.argv[2]) if len(sys.argv) > 2 else 400; H = int(sys.argv[3]) if len(sys.argv) > 3 else 300
name = os.path.basename(page).rsplit('.', 1)[0]
chrpage = page
if page.endswith('.svg'):
    os.makedirs(os.path.join(root, 'build/canvastest'), exist_ok=True)
    chrpage = os.path.join(root, 'build/canvastest', name + '.wrap.html')
    open(chrpage, 'w').write('<!doctype html><body style="margin:0;background:#fff"><img src="file://%s" width="%d" height="%d" style="display:block"></body>' % (page, W, H))
    os.environ['ZW'] = str(W); os.environ['ZH'] = str(H)
subprocess.run(['sh', os.path.join(d, 'lauf.sh'), page, str(W), str(H), '500'], check=True, stderr=subprocess.DEVNULL if os.environ.get('LEISE') else None)
with sync_playwright() as p:
    b = p.chromium.launch(executable_path='/opt/pw-browsers/chromium' if os.path.exists('/opt/pw-browsers/chromium') else None, args=['--force-device-scale-factor=1'])
    pg = b.new_page(viewport={'width': W, 'height': H}); pg.on('console', lambda m: print('chromium:', m.text))
    pg.goto('file://' + chrpage); pg.wait_for_timeout(600)
    out = os.path.join(root, 'build/canvastest', name + '.chr.png'); pg.screenshot(path=out, clip={'x': 0, 'y': 0, 'width': W, 'height': H}); b.close()
a = np.array(Image.open(os.path.join(root, 'build/canvastest', name + '.png')).convert('RGB')).astype(int)
c = np.array(Image.open(out).convert('RGB')).astype(int)
df = np.abs(a - c).max(axis=2)
print('%s mean=%.3f max=%d bad>32=%d of %d' % (name, df.mean(), df.max(), (df > 32).sum(), df.size))
img = np.concatenate([a, c, np.repeat(np.minimum(df * 4, 255)[:, :, None], 3, axis=2)], axis=1).astype(np.uint8)
Image.fromarray(img).save(os.path.join(root, 'build/canvastest', name + '.cmp.png'))
