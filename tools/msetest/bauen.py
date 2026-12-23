#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Setzt aus zwei fragmentierten MP4 (A: kleine Aufloesung, B: grosse) einen Strom mit Aufloesungswechsel zusammen:
# Init A, Fragmente von A bis Sekunde T, Init B, Fragmente von B ab Sekunde T.
import sys, struct
def boxen(p):
    d = open(p, 'rb').read(); o = 0; r = []
    while o < len(d):
        sz, ty = struct.unpack('>I4s', d[o:o+8]); r.append((ty, d[o:o+sz])); o += sz
    return r
def tfdt(moof):
    i = moof.find(b'tfdt'); v = moof[i+4]
    return struct.unpack('>Q', moof[i+8:i+16])[0] if v == 1 else struct.unpack('>I', moof[i+8:i+12])[0]
a, b, t, tsb, out = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), sys.argv[5]
tsa = 12800   # Zeitbasis von A (ffmpeg, 25 Bilder/s); tsb die von B
res = b''
def teil(p, von, bis, init):
    global res
    bx = boxen(p)
    if init: res += b''.join(x[1] for x in bx if x[0] in (b'ftyp', b'moov'))
    for k in range(len(bx)):
        if bx[k][0] == b'moof':
            tt = tfdt(bx[k][1])
            if von <= tt < bis: res += bx[k][1] + bx[k+1][1]
teil(a, 0, t * tsa, True)
teil(b, t * tsb, 1 << 60, True)
open(out, 'wb').write(res)
