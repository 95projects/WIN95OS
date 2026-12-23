#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
#
# Unabhaengige Python-Umsetzung der SMS-Kodierung (3GPP TS 23.038 / 23.040) fuer die Pruefwerte von
# tools/smskern_test.c. Absichtlich anders aufgebaut als userlib/smskern.h (Ganzzahl-Arithmetik ueber
# einen grossen Bitstring statt Bit-fuer-Bit-Schleifen, Alphabet als Text).
# Aufruf: python3 tools/smskern_ref.py > tools/smskern_vektoren.txt
import sys

BASIC = ("@£$¥èéùìòÇ\nØø\rÅå"
         "Δ_ΦΓΛΩΠΨΣΘΞ\x1bÆæßÉ"
         " !\"#¤%&'()*+,-./"
         "0123456789:;<=>?"
         "¡ABCDEFGHIJKLMNOPQRSTUVWXYZÄÖÑÜ§"
         "¿abcdefghijklmnopqrstuvwxyzäöñüà")
assert len(BASIC) == 128
EXT = {'\f': 0x0A, '^': 0x14, '{': 0x28, '}': 0x29, '\\': 0x2F, '[': 0x3C, '~': 0x3D, ']': 0x3E, '|': 0x40, '€': 0x65}
EXTR = {v: k for k, v in EXT.items()}

def to_septets(text):
    out = []
    for ch in text:
        if ch in EXT: out += [0x1B, EXT[ch]]
        elif ch != '\x1b' and ch in BASIC: out.append(BASIC.index(ch))
        else: return None
    return out

def pack(septets, startbit):
    v = 0
    for i, s in enumerate(septets): v |= s << (startbit + 7 * i)
    nb = (startbit + 7 * len(septets) + 7) // 8
    return v.to_bytes(nb, 'little')

def addr(num):
    intl = num.startswith('+'); d = num.lstrip('+')
    b = bytearray([len(d), 0x91 if intl else 0x81])
    for i in range(0, len(d), 2):
        lo = int(d[i]); hi = int(d[i + 1]) if i + 1 < len(d) else 15
        b.append(hi << 4 | lo)
    return bytes(b)

def submit(num, text, ref):
    sept = to_septets(text)
    if sept is not None:
        units = sept; gsm = True; single, per = 160, 153
    else:
        u16 = text.encode('utf-16-be'); gsm = False; single, per = 70, 67
    # Einheiten (atomar) bilden
    if gsm:
        atoms = []; i = 0
        while i < len(sept):
            if sept[i] == 0x1B: atoms.append(sept[i:i + 2]); i += 2
            else: atoms.append(sept[i:i + 1]); i += 1
        total = len(sept)
    else:
        atoms = []; i = 0
        while i < len(u16):
            hi = u16[i]
            if 0xD8 <= hi < 0xDC: atoms.append(u16[i:i + 4]); i += 4
            else: atoms.append(u16[i:i + 2]); i += 2
        total = len(u16) // 2
    multi = total > single
    limit = per if multi else single
    parts = []; cur = []; curn = 0
    for a in atoms:
        w = len(a) if gsm else len(a) // 2
        if curn + w > limit: parts.append(cur); cur = []; curn = 0
        cur.append(a); curn += w
    if cur: parts.append(cur)
    res = []
    for idx, p in enumerate(parts, 1):
        b = bytearray([0x41 if multi else 0x01, 0x00]) + addr(num) + bytes([0x00, 0x00 if gsm else 0x08])
        udh = bytes([5, 0, 3, ref, len(parts), idx]) if multi else b''
        if gsm:
            sp = [x for a in p for x in a]
            fill = (7 - (len(udh) * 8) % 7) % 7 if udh else 0
            ud = pack(sp, len(udh) * 8 + fill)
            udl = (len(udh) * 8 + fill) // 7 + len(sp)
            b += bytes([udl]) + udh + ud[len(udh):]
        else:
            data = b''.join(p)
            b += bytes([len(udh) + len(data)]) + udh + data
        res.append((len(b), '00' + b.hex().upper()))
    return res

def deliver(oa, text, scts, dcs=None, ref=None, tot=None, seq=None, intl=True, alnum=False):
    # SMS-DELIVER mit SMSC 07911326040000F0 (erfunden)
    smsc = bytes.fromhex('07911326040000F0')
    sept = to_septets(text)
    gsm = sept is not None and dcs != 8
    fo = 0x04 | (0x40 if ref is not None else 0)
    if alnum:
        s = to_septets(oa); a = pack(s, 0); ab = bytes([len(s) * 7 // 4 + (1 if (len(s) * 7) % 4 else 0), 0xD0]) + a
    else:
        d = oa.lstrip('+'); ab = bytes([len(d), 0x91 if oa.startswith('+') else 0x81])
        for i in range(0, len(d), 2):
            lo = int(d[i]); hi = int(d[i + 1]) if i + 1 < len(d) else 15
            ab += bytes([hi << 4 | lo])
    ts = b''
    for x in scts[:6]: ts += bytes([(x % 10) << 4 | x // 10])
    tz = scts[6]; neg = tz < 0; tz = abs(tz)
    tzb = (tz % 10) << 4 | (tz // 10) | (0x08 if neg else 0)
    ts += bytes([tzb])
    if gsm:
        udh = bytes([5, 0, 3, ref, tot, seq]) if ref is not None else b''
        fill = (7 - (len(udh) * 8) % 7) % 7 if udh else 0
        ud = pack(sept, len(udh) * 8 + fill)
        udl = (len(udh) * 8 + fill) // 7 + len(sept)
        body = bytes([udl]) + udh + ud[len(udh):]
        dcsb = 0
    else:
        data = text.encode('utf-16-be')
        udh = bytes([5, 0, 3, ref, tot, seq]) if ref is not None else b''
        body = bytes([len(udh) + len(data)]) + udh + data
        dcsb = 8
    pdu = smsc + bytes([fo]) + ab + bytes([0, dcsb]) + ts + body
    return pdu.hex().upper()

NUMS = ['+4915112345678', '01701234567', '+491234', '112', '+4930123456789012']
TEXTS = [
    'hellohello', 'Hallo Welt!', 'Gruesse: @ $ £ ¥ è é ù ì ò Ç Ø ø Å å Æ æ ß É ¤ ¡ Ä Ö Ñ Ü § ¿ ä ö ñ ü à',
    'Preis 5 € [a] {b} ~ ^ | \\ ok', 'x' * 160, 'x' * 161, 'y' * 306, 'y' * 307, '€' * 80, '€' * 81,
    'Привет, мир', 'Жж' * 35, 'Жж' * 36, 'Жж' * 67, 'Emoji 😀 Test', '😀' * 34, '😀' * 35, 'Zeile1\nZeile2', 'a' * 152 + '€' + 'b',
]

def main():
    ref = 77
    for n in NUMS[:2]:
        for t in TEXTS:
            for i, (ln, hx) in enumerate(submit(n, t, ref)):
                print('S', n, t.encode('utf-8').hex() or '-', ref, i, len(submit(n, t, ref)), ln, hx)
    for n in NUMS[2:]:
        t = TEXTS[1]
        for i, (ln, hx) in enumerate(submit(n, t, ref)):
            print('S', n, t.encode('utf-8').hex(), ref, i, 1, ln, hx)
    # Empfang
    D = [
        ('+4915112345678', 'Hallo Welt!', [26, 12, 19, 21, 7, 9, 4], {}),
        ('01701234567', 'Preis 5 € [a] ä ö ü ß', [26, 1, 2, 3, 4, 5, -8], {}),
        ('+4930123', 'Привет', [26, 12, 31, 23, 59, 59, 36], {'dcs': 8}),
        ('+4915198765432', 'Teil eins ' + 'x' * 100, [26, 12, 19, 21, 7, 9, 4], {'ref': 9, 'tot': 2, 'seq': 1}),
        ('+4915198765432', 'Teil zwei mit Umlaut ü', [26, 12, 19, 21, 7, 11, 4], {'ref': 9, 'tot': 2, 'seq': 2}),
        ('Telekom', 'Guthaben 10', [26, 12, 19, 8, 0, 0, 4], {'alnum': True}),
        ('+49301234', 'Emoji 😀 ok', [26, 12, 19, 8, 0, 0, 4], {'dcs': 8}),
        ('+4915198765432', 'Привет ' + 'Ж' * 30, [26, 12, 19, 21, 7, 9, 4], {'ref': 3, 'tot': 3, 'seq': 2, 'dcs': 8}),
    ]
    for oa, t, sc, kw in D:
        hx = deliver(oa, t, sc, kw.get('dcs'), kw.get('ref'), kw.get('tot'), kw.get('seq'), alnum=kw.get('alnum', False))
        zt = '20%02d-%02d-%02d_%02d:%02d:%02d_tz=%d' % tuple(sc)
        print('D', hx, oa, t.encode('utf-8').hex(), zt, kw.get('ref', 0), kw.get('tot', 0), kw.get('seq', 0))

main()
