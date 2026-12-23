#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# lauf_dir.py <ausgabe.json> <verzeichnis>... : Reftests mit $HARNESS laufen lassen, Ergebnis je Datei speichern
import sys, os, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__))); import wpt as W
from concurrent.futures import ThreadPoolExecutor
fs = list(W.dateien(sys.argv[2:], 'ref'))
def eins(p):
    try: return os.path.relpath(p, W.WPT), W.reftest(p)
    except Exception as e: return os.path.relpath(p, W.WPT), {'s': 'fehler', 'e': repr(e)}
r = {k: v for k, v in ThreadPoolExecutor(2).map(eins, fs) if v is not None}
json.dump(r, open(sys.argv[1], 'w'))
from collections import Counter; print(Counter(v['s'] for v in r.values()))
