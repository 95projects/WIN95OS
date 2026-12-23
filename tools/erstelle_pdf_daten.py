#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Erzeugt userlib/pdf_daten.h (Glyphennamen -> Unicode, Standard-Encodings, CFF-Standardnamen, Zapf-Dingbats)
und userlib/pdf_fontdata.h (Ersatzschriften als C-Arrays).

Eingaben: fontTools (pip), Liberation-/DejaVu-Schriften (apt: fonts-liberation, fonts-dejavu-core),
          matplotlib (Symbol.afm / ZapfDingbats.afm), pdfjs-dist (Zapf-Dingbats-Namen) -- nur zum Erzeugen.
Die erzeugten Dateien liegen im Archiv; dieses Skript wird zum Bauen nicht gebraucht."""
import sys, os, re, subprocess
from fontTools import agl
from fontTools.encodings.StandardEncoding import StandardEncoding
from fontTools.encodings.MacRoman import MacRoman
from fontTools.cffLib import cffStandardStrings

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '..', 'userlib')

def cstr(s): return '"' + s.replace('\\', '\\\\').replace('"', '\\"') + '"'

# Namen -> Unicode (AGL), plus Zapf
names = {}
pj0 = os.environ.get('PDFJS', os.path.expanduser('~/.npm-global/lib/node_modules/pdfjs-dist/build/pdf.worker.mjs'))
t0 = open(pj0, encoding='utf8').read()
i0 = t0.index('const getGlyphsUnicode'); b0 = t0[i0:]; b0 = b0[:b0.index('});')]
for m in re.finditer(r't\.(\w+) = (0x[0-9a-fA-F]+);', b0):
    names[m.group(1)] = int(m.group(2), 16)
for n, u in agl.AGL2UV.items():
    names.setdefault(n, u)
zap = {}
pj = os.environ.get('PDFJS', os.path.expanduser('~/.npm-global/lib/node_modules/pdfjs-dist/build/pdf.worker.mjs'))
txt = open(pj, encoding='utf8').read()
i = txt.index('const getDingbatsGlyphsUnicode')
blk = txt[i:i + 20000]
blk = blk[:blk.index('});')]
for m in re.finditer(r't\.(\w+) = (0x[0-9a-fA-F]+);', blk):
    zap[m.group(1)] = int(m.group(2), 16)
for n, u in zap.items(): names.setdefault(n, u)
srt = sorted(names.items(), key=lambda kv: kv[0].encode())
pool = bytearray(); offs = []
for n, u in srt:
    offs.append(len(pool)); pool += n.encode() + b'\0'

def enc_list(lst):
    return [x if x and x != '.notdef' else '' for x in lst]

# WinAnsi
def u2name(u):
    n = agl.UV2AGL.get(u)
    return n if n else ''
win = [''] * 256
for c in range(32, 256):
    try: ch = bytes([c]).decode('cp1252')
    except: ch = None
    if ch is None: continue
    nm = u2name(ord(ch))
    win[c] = nm
for c in range(128, 160):
    if not win[c]: win[c] = 'bullet'
win[0xA0] = 'space'; win[0xAD] = 'hyphen'; win[0x7F] = 'bullet'
win[0x27] = 'quotesingle'; win[0x60] = 'grave'; win[0x2D] = 'hyphen'; win[0x20] = 'space'
win[0xB5] = 'mu'; win[0xB7] = 'periodcentered'; win[0xB4] = 'acute'; win[0xB8] = 'cedilla'; win[0xAF] = 'macron'; win[0xA8] = 'dieresis'
win[0x2D]='hyphen'
std = enc_list(StandardEncoding)
mac = enc_list(MacRoman)
mac[0xCA] = 'space'
# Symbol / ZapfDingbats aus AFM
def afm_enc(path):
    e = [''] * 256
    for line in open(path):
        m = re.match(r'C\s+(-?\d+)\s*;\s*WX\s+\d+\s*;\s*N\s+(\S+)', line)
        if m and int(m.group(1)) >= 0: e[int(m.group(1))] = m.group(2)
    return e
afmdir = '/usr/local/lib/python3.11/dist-packages/matplotlib/mpl-data/fonts/pdfcorefonts/'
sym = afm_enc(afmdir + 'Symbol.afm'); zapf = afm_enc(afmdir + 'ZapfDingbats.afm')

h = []
h.append('/* ERZEUGT von tools/erstelle_pdf_daten.py — nicht von Hand aendern. */')
h.append('#ifndef PDF_DATEN_H\n#define PDF_DATEN_H\n#include <stdint.h>')
h.append('#define PDF_AGL_N %d' % len(srt))
# Namenspool als Zeichenkettenliteral (in Stuecken)
def lit(b):
    out = []; line = ''
    for ch in b:
        s = '\\000' if ch == 0 else chr(ch)
        line += s
        if len(line) > 100: out.append('"' + line + '"'); line = ''
    if line: out.append('"' + line + '"')
    return '\n'.join(out)
h.append('static const char pdf_agl_pool[%d] =\n%s;' % (len(pool) + 1, lit(pool)))
h.append('static const uint16_t pdf_agl_off[PDF_AGL_N] = {' + ','.join(str(o) for o in offs) + '};')
h.append('static const uint32_t pdf_agl_uni[PDF_AGL_N] = {' + ','.join(str(u) for n, u in srt) + '};')
def enc_c(name, lst):
    h.append('static const char* const %s[256] = {%s};' % (name, ','.join(cstr(x) for x in lst)))
enc_c('pdf_enc_standard', std); enc_c('pdf_enc_winansi', win); enc_c('pdf_enc_macroman', mac)
enc_c('pdf_enc_symbol', sym); enc_c('pdf_enc_zapf', zapf)
h.append('static const char* const pdf_cff_std[%d] = {%s};' % (len(cffStandardStrings), ','.join(cstr(x) for x in cffStandardStrings)))
from fontTools.ttLib.tables._p_o_s_t import standardGlyphOrder
h.append('static const char* const pdf_mac_glyphnamen[%d] = {%s};' % (len(standardGlyphOrder), ','.join(cstr(x) for x in standardGlyphOrder)))
h.append('#endif')
open(os.path.join(OUT, 'pdf_daten.h'), 'w').write('\n'.join(h) + '\n')
print('pdf_daten.h', len(srt), 'Namen')

# ---- Ersatzschriften (Liberation Sans/Serif/Mono + DejaVu Sans als Teilmenge) ----
RANGES = "U+0020-007E,U+00A0-017F,U+0192,U+02C6-02DC,U+0370-03FF,U+0400-045F,U+2000-206F,U+20AC,U+2116,U+2122,U+2190-21FF,U+2200-22FF,U+25A0-25FF,U+FB01-FB02"
DVR = "U+0020-007E,U+00A0-00FF,U+0370-03FF,U+2000-206F,U+2190-21FF,U+2200-22FF,U+2300-23FF,U+25A0-25FF,U+2600-27BF,U+2900-297F,U+2B00-2BFF"
import tempfile
fl = '/usr/share/fonts/truetype/liberation/Liberation%s-%s.ttf'
jobs = []
for fam in ('Sans', 'Serif', 'Mono'):
    for sty in ('Regular', 'Bold', 'Italic', 'BoldItalic'):
        jobs.append(('L%s%s' % (fam, sty), fl % (fam, sty), RANGES))
jobs.append(('DVSans', '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf', DVR))
fd = ['/* ERZEUGT von tools/erstelle_pdf_daten.py — Ersatzschriften: Liberation (SIL OFL 1.1), DejaVu (Bitstream Vera/Public Domain-aehnliche Lizenz). */',
      '#ifndef PDF_FONTDATA_H\n#define PDF_FONTDATA_H\n#include <stdint.h>']
tmp = tempfile.mkdtemp()
tot = 0
for nm, src, rng in jobs:
    o = os.path.join(tmp, nm + '.ttf')
    subprocess.run(['pyftsubset', src, '--unicodes=' + rng, '--no-hinting', '--layout-features=',
                    '--drop-tables+=GSUB,GPOS,GDEF,DSIG,kern,name,post,OS/2,gasp,prep,fpgm,cvt,FFTM', '--output-file=' + o],
                   check=True, stderr=subprocess.DEVNULL)
    b = open(o, 'rb').read(); tot += len(b)
    fd.append('static const uint8_t pdf_fd_%s[%d] = {%s};' % (nm, len(b), ','.join(str(x) for x in b)))
fd.append('typedef struct { const char* name; const uint8_t* d; uint32_t n; } pdf_fd_t;')
fd.append('static const pdf_fd_t pdf_fd_liste[] = {')
for nm, src, rng in jobs:
    fd.append('  { "%s", pdf_fd_%s, sizeof pdf_fd_%s },' % (nm, nm, nm))
fd.append('};\n#define PDF_FD_N %d\n#endif' % len(jobs))
open(os.path.join(OUT, 'pdf_fontdata.h'), 'w').write('\n'.join(fd) + '\n')
print('pdf_fontdata.h', tot, 'Byte Schriften')
