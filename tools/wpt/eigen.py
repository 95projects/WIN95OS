#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# eigen.py seite.html [w h]: unsere Engine ($HARNESS) und Chromium nebeneinander -> tmp/eigen_<name>.png
import sys, os, io, numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); import wpt as W
p = os.path.abspath(sys.argv[1]); w = int(sys.argv[2]) if len(sys.argv) > 2 else 400; h = int(sys.argv[3]) if len(sys.argv) > 3 else 400
html, s = W.vorbereiten(p); rc, px, e = W.harness(html, s, w=w, h=h)
if os.environ.get('LOG'): print(e[-3000:])
a = np.frombuffer(px, np.uint8).reshape(h, w, 3)
from playwright.sync_api import sync_playwright
with sync_playwright() as pw:
    b = pw.chromium.launch(args=['--force-device-scale-factor=1']); pg = b.new_page(viewport={'width': w, 'height': h})
    pg.goto('file://' + p); pg.wait_for_timeout(300)
    c = np.array(Image.open(io.BytesIO(pg.screenshot())).convert('RGB')); b.close()
img = np.concatenate([a, np.full((h, 4, 3), 200, np.uint8), c], axis=1)
o = os.path.join(W.TMP, 'eigen_' + os.path.basename(p).split('.')[0] + '.png'); Image.fromarray(img).save(o); print(o)
