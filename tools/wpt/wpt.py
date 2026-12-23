#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""WPT-Laeufer fuer die Win95OS-Browser-Engine (Host-Harness tools/canvastest).
  wpt.py ref <verzeichnis|datei>...   Reftests: Test und Referenz mit unserer Engine rendern, Pixel vergleichen
  wpt.py js  <verzeichnis|datei>...   testharness.js-Tests: Unterergebnisse zaehlen
Ergebnisse: ergebnis_<art>.json (pro Datei), Zusammenfassung auf stdout."""
import sys, os, re, json, subprocess, hashlib
from concurrent.futures import ThreadPoolExecutor
HIER = os.path.dirname(os.path.abspath(__file__))
WPT = os.environ.get('WPT') or os.path.join(HIER, 'wpt')
SRC = os.environ.get('W95SRC') or os.path.abspath(os.path.join(HIER, '../..'))
HARNESS = os.environ.get('HARNESS') or os.path.join(SRC, 'build/canvastest/harness')
TMP = os.path.join(HIER, 'tmp'); os.makedirs(TMP, exist_ok=True)
AHEM = os.path.join(WPT, 'fonts/Ahem.ttf')
W, H = 800, 600

def lies(p):
    with open(p, 'rb') as f: return f.read().decode('utf-8', 'replace')

def aufloesen(basis_datei, href):
    href = href.split('#')[0].split('?')[0]
    if re.match(r'^[a-z]+:', href): return None
    if href.startswith('/'): return os.path.join(WPT, href.lstrip('/'))
    return os.path.normpath(os.path.join(os.path.dirname(basis_datei), href))

def css_holen(pfad, schriften, tiefe=0):
    if tiefe > 4 or not pfad or not os.path.exists(pfad): return ''
    t = lies(pfad)
    def imp(m):
        return css_holen(aufloesen(pfad, m.group(2)), schriften, tiefe + 1)
    t = re.sub(r'@import\s+(url\()?\s*["\']?([^"\')\s;]+)["\']?\s*\)?[^;]*;', imp, t)
    return css_schriften(pfad, t, schriften)

def css_schriften(pfad, t, schriften):
    for m in re.finditer(r'@font-face\s*\{([^}]*)\}', t, re.I):
        b = m.group(1)
        fam = re.search(r'font-family\s*:\s*["\']?([^;"\']+)', b, re.I)
        src = re.search(r'url\(\s*["\']?([^"\')]+)', b, re.I)
        if not fam or not src: continue
        p = aufloesen(pfad, src.group(1))
        if not p or not os.path.exists(p): continue
        stil = (1 if re.search(r'font-weight\s*:\s*(bold|[6-9]00)', b, re.I) else 0) | (2 if re.search(r'font-style\s*:\s*(italic|oblique)', b, re.I) else 0)
        schriften.append('%s|%d|%s' % (fam.group(1).strip(), stil, p))
    return t

BILD = re.compile(r'<img\b|<image\b|<object\b|<embed\b|<video\b|<iframe\b|<frame|url\(\s*["\']?[^)]*\.(png|gif|jpe?g|svg|webp|bmp|ico)|<input[^>]+type\s*=\s*["\']?image|-webkit-|::?(first-letter|first-line|marker)', re.I)

def vorbereiten(pfad, mit_skripten=False):
    """Datei -> (html, schriften, hinweis); verlinkte Blaetter/Skripte eingebettet"""
    t = lies(pfad); schriften = ['ahem|0|' + AHEM]
    def link(m):
        tag = m.group(0)
        if not re.search(r'rel\s*=\s*["\']?stylesheet', tag, re.I): return tag
        h = re.search(r'href\s*=\s*["\']([^"\']+)', tag, re.I)
        if not h: return tag
        return '<style>' + css_holen(aufloesen(pfad, h.group(1)), schriften) + '</style>'
    t = re.sub(r'<link\b[^>]*>', link, t, flags=re.I)
    t = re.sub(r'<style\b[^>]*>(.*?)</style>', lambda m: '<style>' + css_schriften(pfad, re.sub(r'@import\s+(url\()?\s*["\']?([^"\')\s;]+)["\']?\s*\)?[^;]*;', lambda n: css_holen(aufloesen(pfad, n.group(2)), schriften), m.group(1)), schriften) + '</style>', t, flags=re.I | re.S)
    if mit_skripten:
        def skript_g(m):
            class G:
                def group(self, i): return m.group(1) or m.group(2) or m.group(3)
            return skript(G())
        def skript(m):
            src = m.group(1)
            if src in ('/resources/testharnessreport.js',):
                return '<script>' + lies(os.path.join(HIER, 'report.js')) + '</script>'
            p = aufloesen(pfad, src)
            if not p or not os.path.exists(p): return '<script>console.log("W95WPT fehlt-skript ' + src.replace('"', '') + '")</script>'
            return '<script>' + lies(p).replace('</script', '<\\/script') + '</script>'
        t = re.sub(r'<script\b[^>]*\bsrc\s*=\s*(?:"([^"]+)"|\'([^\']+)\'|([^\s>"\']+))[^>]*>\s*</script>', lambda m: skript_g(m), t, flags=re.I)
    return t, schriften

def harness(html, schriften, ms=200, w=W, h=H, xml=False):
    import threading, uuid
    k = uuid.uuid4().hex
    hp = os.path.join(TMP, k + '.html'); op = os.path.join(TMP, k + '.ppm')
    with open(hp, 'w', encoding='utf-8', errors='replace') as f: f.write(html)
    env = dict(os.environ); env['WF'] = ';'.join(schriften); env['SERIELL'] = '1'
    if xml: env['XML'] = '1'
    try:
        r = subprocess.run([HARNESS, hp, op, str(w), str(h), str(ms)], env=env, capture_output=True, timeout=60)
        rc, err, out = r.returncode, r.stderr.decode('latin-1'), r.stdout.decode('latin-1')
    except subprocess.TimeoutExpired:
        rc, err, out = -999, 'timeout', ''
    px = None
    if rc == 0 and os.path.exists(op):
        with open(op, 'rb') as f: d = f.read()
        i = 0
        for _ in range(3): i = d.index(b'\n', i) + 1
        px = d[i:]
    for p in (hp, op):
        try: os.remove(p)
        except OSError: pass
    return rc, px, err + out

def ist_xml(p): return bool(re.search(r'\.(xht|xhtml)$', p or ''))

def fuzzy(t):
    m = re.search(r'<meta\s+name=["\']?fuzzy["\']?\s+content=["\']([^"\']+)', t, re.I)
    md, tp = 0, 0
    if m:
        for teil in m.group(1).split(';'):
            teil = teil.split(':')[-1]
            if '=' in teil: k, v = teil.split('=', 1)
            else: k, v = ('maxDifference' if md == 0 and tp == 0 and 'maxDifference' not in m.group(1) else 'totalPixels'), teil
            hi = int(v.split('-')[-1]) if v.split('-')[-1].strip().isdigit() else 0
            if 'max' in k.lower(): md = hi
            else: tp = hi
    return md, tp

def vergleich(a, b, md, tp):
    if a is None or b is None or len(a) != len(b): return None
    import numpy as np
    x = np.frombuffer(a, np.uint8).reshape(-1, 3).astype(int); y = np.frombuffer(b, np.uint8).reshape(-1, 3).astype(int)
    d = np.abs(x - y).max(axis=1)
    n = int((d > md).sum())
    return n <= tp, n, int(d.max())

def reftest(pfad):
    t = lies(pfad)
    refs = re.findall(r'<link\b[^>]*rel\s*=\s*["\']?(match|mismatch)["\']?[^>]*>', t, re.I)
    tags = re.findall(r'<link\b[^>]*rel\s*=\s*["\']?(?:match|mismatch)["\']?[^>]*>', t, re.I)
    if not tags: return None
    ziel = []
    for tag in tags:
        art = re.search(r'rel\s*=\s*["\']?(match|mismatch)', tag, re.I).group(1).lower()
        h = re.search(r'href\s*=\s*["\']([^"\']+)', tag, re.I)
        if h: ziel.append((art, aufloesen(pfad, h.group(1))))
    alle = t + ''.join(lies(z) for _, z in ziel if z and os.path.exists(z))
    if BILD.search(alle): return {'s': 'skip', 'grund': 'bild/praefix'}
    if any(not z or not os.path.exists(z) for _, z in ziel): return {'s': 'skip', 'grund': 'ref fehlt'}
    md, tp = fuzzy(t)
    h1, s1 = vorbereiten(pfad)
    rc, a, e = harness(h1, s1, xml=ist_xml(pfad))
    if a is None: return {'s': 'crash', 'rc': rc, 'e': e[-300:]}
    for art, z in ziel:   # einfach: alle match muessen passen
        h2, s2 = vorbereiten(z)
        rc2, b, e2 = harness(h2, s2, xml=ist_xml(z))
        if b is None: return {'s': 'crash-ref', 'rc': rc2, 'e': e2[-300:]}
        v = vergleich(a, b, md, tp)
        gleich = v[0]
        if (art == 'match') != gleich: return {'s': 'fail', 'pix': v[1], 'max': v[2], 'ref': os.path.relpath(z, WPT)}
    return {'s': 'pass'}

def jstest(pfad):
    t = lies(pfad)
    if 'testharness.js' not in t: return None
    h, s = vorbereiten(pfad, True)
    rc, px, out = harness(h, s, ms=3000, w=200, h=100, xml=ist_xml(pfad))
    erg = []; fertig = None
    for z in out.split('\n'):
        if z.startswith('W95WPT T '):
            teile = z[9:].split('\t')
            erg.append((teile[0], teile[1] if len(teile) > 1 else '', teile[2][:200] if len(teile) > 2 else ''))
        elif z.startswith('W95WPT FERTIG'): fertig = z[14:]
    if rc != 0 and not erg: return {'s': 'crash', 'rc': rc, 'e': out[-400:]}
    if fertig is None and not erg: return {'s': 'keinergebnis', 'e': out[-400:]}
    ok = sum(1 for e in erg if e[0] == 'PASS')
    return {'s': 'ok' if fertig else 'unfertig', 'pass': ok, 'n': len(erg), 'harness': fertig, 'fehl': [e for e in erg if e[0] != 'PASS'][:30]}

def dateien(args, art):
    for a in args:
        p = a if os.path.isabs(a) else os.path.join(WPT, a)
        if os.path.isfile(p): yield p; continue
        for wurzel, dirs, fs in os.walk(p):
            dirs[:] = [d for d in dirs if d not in ('support', 'resources', 'reference', 'references', 'tools')]
            for f in sorted(fs):
                if re.search(r'-(ref|notref)\.', f) or not re.search(r'\.(html?|xht|xhtml)$', f): continue
                yield os.path.join(wurzel, f)

def main():
    art = sys.argv[1]; args = sys.argv[2:]
    fn = reftest if art == 'ref' else jstest
    ausgabe = os.path.join(HIER, 'ergebnis_%s.json' % art)
    alt = json.load(open(ausgabe)) if os.path.exists(ausgabe) else {}
    fs = list(dateien(args, art))
    def eins(p):
        try: return os.path.relpath(p, WPT), fn(p)
        except Exception as ex: return os.path.relpath(p, WPT), {'s': 'fehler', 'e': repr(ex)[:300]}
    with ThreadPoolExecutor(2) as ex:
        for i, (k, r) in enumerate(ex.map(eins, fs)):
            if r is not None: alt[k] = r
            if i % 200 == 0: print('...', i, '/', len(fs), flush=True)
    json.dump(alt, open(ausgabe, 'w'), indent=0)
    zus = {}
    for k, r in alt.items():
        if any(k.startswith(os.path.relpath(a if os.path.isabs(a) else os.path.join(WPT, a), WPT)) for a in args):
            zus[r['s']] = zus.get(r['s'], 0) + 1
            if art == 'js' and 'pass' in r: zus['unter_pass'] = zus.get('unter_pass', 0) + r['pass']; zus['unter_n'] = zus.get('unter_n', 0) + r['n']
    print(json.dumps(zus))

if __name__ == '__main__': main()
