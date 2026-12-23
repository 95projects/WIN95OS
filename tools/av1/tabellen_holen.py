#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Erzeugt kernel/av1_tab.inc aus den Tabellen der AV1-Spezifikation (AOMedia, https://github.com/AOMediaCodec/av1-spec).
# Aufruf: tabellen_holen.py <av1-spec-Verzeichnis> <ausgabe.inc>
import re, sys, glob
root, out = sys.argv[1], sys.argv[2]
tabs = {}
order = []
hdr = re.compile(r'^\s*([A-Z][A-Za-z0-9_]*)\s*((?:\[[^\]]*\]\s*)+)=\s*(\{.*)?$')
for f in sorted(glob.glob(root + '/*.md')):
    lines = re.sub(r'/\*.*?\*/', lambda m: re.sub(r'[^\n]', '', m.group(0)), open(f).read(), flags=re.S).split('\n')
    i = 0
    while i < len(lines):
        m = hdr.match(lines[i])
        if not m: i += 1; continue
        name = m.group(1)
        rest = m.group(3) or ''
        j = i
        if not rest:
            j += 1
            while j < len(lines) and not lines[j].strip().startswith('{'): j += 1
            rest = lines[j]
        txt = rest
        d = txt.count('{') - txt.count('}')
        while d > 0:
            j += 1
            txt += '\n' + lines[j]
            d += lines[j].count('{') - lines[j].count('}')
        txt = re.sub(r'//[^\n]*', '', txt); txt = re.sub(r'/\*.*?\*/', '', txt, flags=re.S)
        txt = txt[:txt.rindex('}') + 1]
        if name not in tabs:
            tabs[name] = txt; order.append(name)
        i = j + 1
def parse(t):
    t = re.sub(r'([A-Za-z0-9_])[ \t]*\n[ \t]*([A-Za-z_][A-Za-z0-9_]*)', r'\1,\n\2', t)   # Tippfehler der Spezifikation: fehlendes Komma am Zeilenende
    t = re.sub(r'\{', ' [ ', t); t = re.sub(r'\}', ' ] ', t)
    toks = [x.strip() for x in re.findall(r'\[|\]|[^,\[\]]+', t) if x.strip()]
    pos = 0
    def rd():
        nonlocal pos
        if toks[pos] == '[':
            pos += 1; r = []
            while toks[pos] != ']': r.append(rd())
            pos += 1; return r
        v = toks[pos]; pos += 1; return v
    return rd()
def dims(a):
    if not isinstance(a, list): return []
    ds = [dims(x) for x in a]
    mx = max(ds, key=len) if ds else []
    d = [len(a)]
    if mx:
        n = max((x[0] for x in ds if x), default=0)
        sub = [max(x[k] for x in ds if len(x) > k) for k in range(len(mx))]
        d += sub
    return d
def flat(a):
    if isinstance(a, list):
        for x in a: yield from flat(x)
    else: yield a
def remap(a, f):
    return [remap(x, f) for x in a] if isinstance(a, list) else f(a)
def emit(a, d):
    if len(d) == 1: return '{' + ','.join(a) + '}'
    return '{' + ','.join(emit(x, d[1:]) for x in a) + '}'
o = ['/* Automatisch erzeugt von tools/av1/tabellen_holen.py aus der AV1-Spezifikation (AOMedia). Nicht von Hand aendern. */\n']
for n in order:
    a = parse(tabs[n])
    vals = list(flat(a))
    sym = False
    def ev(v):
        global sym
        if re.fullmatch(r'[-0-9a-fA-Fx*+ ()]+', v) and re.search(r'\d', v) and not re.search(r'[g-wyzG-WYZ]', v.replace('0x','')):
            return str(eval(v))
        return v
    vals2 = [ev(v) for v in vals]
    iv = []
    for v in vals2:
        try: iv.append(int(v, 0))
        except ValueError: sym = True
    if sym:
        a = remap(a, ev); lo, hi = -1, 8191
    else:
        a = remap(a, ev); lo, hi = min(iv), max(iv)
    d = dims(a)
    if sym: t = 'int16_t'
    elif lo >= 0 and hi < 256: t = 'uint8_t'
    elif lo >= -128 and hi < 128: t = 'int8_t'
    elif lo >= 0 and hi < 65536: t = 'uint16_t'
    elif lo >= -32768 and hi < 32768: t = 'int16_t'
    else: t = 'int32_t'
    o.append(f"static const {t} {n}{''.join(f'[{x}]' for x in d)} = {emit(a, d)};\n")
open(out, 'w').write(''.join(o))
print(len(order), 'Tabellen', file=sys.stderr)
