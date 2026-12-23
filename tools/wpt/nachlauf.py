#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# nachlauf.py <alt.json> <praefix> : Tests unter praefix mit $HARNESS neu laufen lassen, Unterschiede zu alt.json zeigen (besser/schlechter)
import sys, os, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); import wpt as W
from concurrent.futures import ThreadPoolExecutor
alt = json.load(open(sys.argv[1])); pre = sys.argv[2]; art = sys.argv[3] if len(sys.argv) > 3 else 'ref'
fn = W.reftest if art == 'ref' else W.jstest
ks = [k for k, v in alt.items() if k.startswith(pre) and v['s'] != 'skip']
def eins(k):
    try: return k, fn(os.path.join(W.WPT, k))
    except Exception as e: return k, {'s': 'fehler', 'e': repr(e)}
neu = dict(ThreadPoolExecutor(2).map(eins, ks))
def gut(r): return r['s'] == 'pass' if art == 'ref' else r.get('pass', 0)
b = [k for k in ks if gut(neu[k]) > gut(alt[k])]; s = [k for k in ks if gut(neu[k]) < gut(alt[k])]
print('besser', len(b), 'schlechter', len(s))
for k in s[:40]: print('  SCHLECHTER', k, neu[k].get('s'), neu[k].get('pass', ''), alt[k].get('pass', ''))
if art == 'js': print('unter-pass alt', sum(v.get('pass', 0) for k, v in alt.items() if k in neu), 'neu', sum(v.get('pass', 0) for v in neu.values()))
else: print('pass alt', sum(1 for k in ks if alt[k]['s'] == 'pass'), 'neu', sum(1 for k in ks if neu[k]['s'] == 'pass'))
json.dump({**alt, **neu}, open(sys.argv[4] if len(sys.argv) > 4 else '/dev/null', 'w'))
