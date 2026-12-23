#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Erzeugt kernel/browserdaten_seiten.c aus intern/*.html (interne Browserseiten about:<name>)
import glob, os, sys
root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
out = ['/* GENERIERT von tools/mkintern.py aus intern/*.html -- nicht von Hand aendern */', '#include "browserdaten_seiten.h"', '']
namen = []
for f in sorted(glob.glob(os.path.join(root, 'intern', '*.html'))):
    n = os.path.basename(f)[:-5]; namen.append(n)
    t = open(f, encoding='utf-8').read()
    b = t.encode('utf-8')
    out.append('static const char seite_%s[] =' % n)
    for i in range(0, len(b), 100):
        c = b[i:i+100].decode('utf-8', 'ignore') if False else None
    # als C-String mit Oktal-Escapes fuer Nicht-ASCII
    s = ''
    for ch in b:
        if ch == 10: s += '\\n"\n    "'
        elif ch == 34: s += '\\"'
        elif ch == 92: s += '\\\\'
        elif 32 <= ch < 127: s += chr(ch)
        else: s += '\\%03o' % ch
    out.append('    "' + s + '";')
out.append('')
out.append('const struct bd_seite bd_seiten[] = {')
for n in namen: out.append('    { "%s", seite_%s, sizeof seite_%s - 1 },' % (n, n, n))
out.append('    { 0, 0, 0 }')
out.append('};')
open(os.path.join(root, 'kernel', 'browserdaten_seiten.c'), 'w').write('\n'.join(out) + '\n')
print('ok', len(namen), 'Seiten')
