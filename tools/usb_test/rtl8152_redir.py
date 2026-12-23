#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Nachgebildeter Realtek RTL8152 im herstellereigenen Modus (usbredir-Server fuer QEMU), nur eine
Konfiguration ohne CDC-ECM. Bildet so viel nach, wie kernel/usb_rtl8152.c anspricht, und beantwortet
ARP, DHCP und Ping im Netz 10.9.0.0/24. Alle Adressen sind erfunden.
Aufruf: rtl8152_redir.py <unix-socket>"""
import asyncio, struct, sys, os

HELLO, DEVICE_CONNECT, INTERFACE_INFO, EP_INFO = 0, 1, 4, 5
SET_CONFIGURATION, GET_CONFIGURATION, CONFIGURATION_STATUS, SET_ALT, GET_ALT, ALT_STATUS, CANCEL, CONTROL, BULK = 6, 7, 8, 9, 10, 11, 21, 100, 101
DEV = bytes([18, 1, 0, 2, 0, 0, 0, 64, 0xDA, 0x0B, 0x52, 0x81, 0, 0x20, 0, 0, 0, 1])
BODY = bytes([9, 4, 0, 0, 2, 0xFF, 0xFF, 0, 0]) + bytes([7, 5, 0x81, 2, 0, 2, 0]) + bytes([7, 5, 0x02, 2, 0, 2, 0])
CFG = bytes([9, 2]) + struct.pack('<H', 9 + len(BODY)) + bytes([1, 1, 0, 0x80, 50]) + BODY
MAC = bytes([2, 0x11, 0x22, 0x33, 0x44, 0x55])
ICH = bytes([2, 0xAA, 0xBB, 0xCC, 0xDD, 1])
IP_ICH, IP_GAST = bytes([10, 9, 0, 1]), bytes([10, 9, 0, 50])


def sagen(*a):
    print('[rtl]', *a, flush=True)


def summe(d):
    if len(d) & 1: d += b'\0'
    s = sum(struct.unpack('>%dH' % (len(d) // 2), d))
    while s >> 16: s = (s & 0xFFFF) + (s >> 16)
    return (~s) & 0xFFFF


class Chip:
    def __init__(self, r, w):
        self.r, self.w = r, w
        self.reg = {}                       # (Bereich, Adresse) -> Byte
        self.wartend, self.rx = [], []
        self.ocp_basis = 0
        self.phy = {}
        self.gemeldet = set()
        self.setze(0x100, 0xe612, struct.pack('<H', 0x4c10))     # Chipversion
        self.setze(0x100, 0xc000, MAC + b'\0\0')

    def setze(self, b, adr, d):
        for i, x in enumerate(d): self.reg[(b, adr + i)] = x

    def hole(self, b, adr, n):
        return bytes(self.reg.get((b, adr + i), 0) for i in range(n))

    def einmal(self, t):
        if t not in self.gemeldet:
            self.gemeldet.add(t); sagen(t)

    def reg_lesen(self, adr, idx, n):
        b = idx & 0x100
        if b and 0xb000 <= adr < 0xc000:
            o = self.ocp_basis | (adr & 0xFFF)
            v = self.phy.get(o, 0x0100 if o == 0xe000 else 0)
            return struct.pack('<I', v)[:n]
        d = bytearray(self.hole(b, adr, n))
        if b and adr == 0xe908: d[0] = 0x0b                     # Verbindung, 100 Mbit, voll
        if b and adr == 0xe84c and n >= 4: d[3] |= 0x02        # 0xe84f: LINK_LIST_READY
        if b and adr == 0xe810 and n >= 4: d[3] &= ~0x10        # 0xe813: Ruecksetzen beendet
        return bytes(d)

    def reg_schreiben(self, adr, idx, d):
        b, frei = idx & 0x100, idx & 0xFF
        neu = [(adr + i, x) for i, x in enumerate(d[:8]) if frei & (1 << (i & 3)) or (frei == 0x3f and i < 6)]
        if frei == 0x3f: neu = [(adr + i, x) for i, x in enumerate(d[:6])]
        if b and 0xb000 <= adr < 0xc000:
            o = self.ocp_basis | (adr & 0xFFF)
            w = struct.unpack('<I', d[:4])[0]
            w = (w >> 16) if frei & 0x0C else (w & 0xFFFF)
            o += 2 if frei & 0x0C else 0
            self.phy[o] = w
            if o in (0xa408, 0xa400): self.einmal('PHY Register %04x = %04x' % (o, w))
            return
        for a, x in neu: self.reg[(b, a)] = x
        if b and adr == 0xe86c: self.ocp_basis = struct.unpack('<H', self.hole(b, 0xe86c, 2))[0]
        if b and adr == 0xc010: self.einmal('RCR = %08x' % struct.unpack('<I', self.hole(b, 0xc010, 4)))
        if b and adr == 0xe810 and self.hole(b, 0xe813, 1)[0] & 0x0c == 0x0c: self.einmal('Senden und Empfangen ein')

    def rahmen(self, f):
        """vom Gast: ARP, DHCP, Ping"""
        typ = f[12:14]
        if typ == b'\x08\x06' and f[20:22] == b'\0\1' and f[38:42] == IP_ICH:
            self.an_gast(typ, f[14:20] + b'\0\2' + ICH + IP_ICH + f[22:28] + f[28:32])
        elif typ == b'\x08\x00':
            ip = f[14:]; kopf = (ip[0] & 15) * 4
            if ip[9] == 17 and ip[kopf + 2:kopf + 4] == b'\0\x43':
                q = ip[kopf + 8:]
                i, art = 240, 0
                while i < len(q) and q[i] != 255:
                    if q[i] == 0: i += 1; continue
                    if q[i] == 53: art = q[i + 2]
                    i += 2 + q[i + 1]
                antw = 2 if art == 1 else 5
                sagen('DHCP', 'DISCOVER' if art == 1 else 'REQUEST')
                d = bytearray(240); d[0] = 2; d[1] = 1; d[2] = 6; d[4:8] = q[4:8]; d[10:12] = q[10:12]
                d[16:20] = IP_GAST; d[20:24] = IP_ICH; d[28:34] = q[28:34]; d[236:240] = bytes([99, 130, 83, 99])
                d += bytes([53, 1, antw, 54, 4]) + IP_ICH + bytes([51, 4, 0, 1, 0x51, 0x80, 1, 4, 255, 255, 255, 0, 3, 4]) + IP_ICH + bytes([255])
                d += bytes(300 - len(d)) if len(d) < 300 else b''
                self.ip(17, IP_ICH, bytes([255] * 4), struct.pack('>HHHH', 67, 68, 8 + len(d), 0) + d)
            elif ip[9] == 1 and ip[kopf] == 8:
                laenge = struct.unpack('>H', ip[2:4])[0]
                icmp = bytearray(ip[kopf:laenge]); icmp[0] = 0; icmp[2:4] = b'\0\0'; icmp[2:4] = struct.pack('>H', summe(bytes(icmp)))
                sagen('Ping')
                self.ip(1, IP_ICH, ip[12:16], bytes(icmp))

    def ip(self, proto, von, nach, daten):
        h = bytearray(struct.pack('>BBHHHBBH', 0x45, 0, 20 + len(daten), 1, 0, 64, proto, 0) + von + nach)
        h[10:12] = struct.pack('>H', summe(bytes(h)))
        self.an_gast(b'\x08\x00', bytes(h) + daten)

    def an_gast(self, typ, nutz):
        f = MAC + ICH + typ + nutz
        f += bytes(max(0, 60 - len(f))) + b'\x12\x34\x56\x78'
        v = struct.pack('<IIIIII', len(f), 0, 0, 0, 0, 0) + f
        v += bytes(-len(f) % 8)
        self.rx.append(v); self.pumpen()

    def send(self, typ, ident, payload=b''):
        self.w.write(struct.pack('<IIQ', typ, len(payload), ident) + payload)

    def pumpen(self):
        while self.wartend and self.rx:
            ident, n = self.wartend.pop(0)
            d = b''
            while self.rx and len(d) + len(self.rx[0]) <= n: d += self.rx.pop(0)
            self.send(BULK, ident, struct.pack('<BBHIH', 0x81, 0, len(d), 0, 0) + d)

    async def run(self):
        caps = (1 << 1) | (1 << 4) | (1 << 5) | (1 << 6)
        self.w.write(struct.pack('<III', HELLO, 68, 0) + b'rtl8152test'.ljust(64, b'\0') + struct.pack('<I', caps))
        t, ln, _ = struct.unpack('<III', await self.r.readexactly(12))
        await self.r.readexactly(ln)
        self.send(INTERFACE_INFO, 0, struct.pack('<I', 1) + bytes(32) + bytes([255]) + bytes(31) + bytes([255]) + bytes(31) + bytes(32))
        types = bytearray([255] * 32); ivl = bytearray(32); ifs = bytearray(32); mps = [0] * 32
        types[0] = types[16] = 0; mps[0] = mps[16] = 64
        types[17] = 2; mps[17] = 512; types[2] = 2; mps[2] = 512
        self.send(EP_INFO, 0, bytes(types) + bytes(ivl) + bytes(ifs) + struct.pack('<32H', *mps))
        self.send(DEVICE_CONNECT, 0, struct.pack('<BBBBHHH', 2, 0, 0, 0, 0x0BDA, 0x8152, 0x2000))
        await self.w.drain()
        aus = bytearray()
        while True:
            t, ln, ident = struct.unpack('<IIQ', await self.r.readexactly(16))
            p = await self.r.readexactly(ln) if ln else b''
            if t == CONTROL:
                ep, req, rt, st, val, idx, wl = struct.unpack_from('<BBBBHHH', p)
                out = b''; status = 0; laenge = 0
                if rt == 0x80 and req == 6:
                    out = (DEV if val >> 8 == 1 else CFG if val >> 8 == 2 else b'')[:wl]; laenge = len(out)
                elif rt == 0xC0 and req == 5:
                    out = self.reg_lesen(val, idx, wl); laenge = len(out)
                elif rt == 0x40 and req == 5:
                    self.reg_schreiben(val, idx, p[10:]); laenge = wl
                self.send(CONTROL, ident, struct.pack('<BBBBHHH', ep, req, rt, status, val, idx, laenge) + out)
            elif t == BULK:
                ep, st, l, sid, lh = struct.unpack_from('<BBHIH', p)
                l |= lh << 16
                if ep & 0x80:
                    self.wartend.append((ident, l)); self.pumpen()
                else:
                    d = p[10:]
                    self.send(BULK, ident, struct.pack('<BBHIH', ep, 0, l & 0xFFFF, 0, l >> 16))
                    if len(d) > 8:
                        k = struct.unpack('<I', d[:4])[0]
                        if k & 0xC0000000 != 0xC0000000 or (k & 0xFFFF) != len(d) - 8: sagen('FEHLER Sendekopf %08x %d' % (k, len(d)))
                        else: self.rahmen(bytes(d[8:]))
            elif t == CANCEL:
                self.wartend = [b for b in self.wartend if b[0] != ident]
            elif t == SET_CONFIGURATION: self.send(CONFIGURATION_STATUS, ident, struct.pack('<BB', 0, p[0]))
            elif t == GET_CONFIGURATION: self.send(CONFIGURATION_STATUS, ident, struct.pack('<BB', 0, 1))
            elif t == SET_ALT: self.send(ALT_STATUS, ident, struct.pack('<BBB', 0, p[0], p[1]))
            elif t == GET_ALT: self.send(ALT_STATUS, ident, struct.pack('<BBB', 0, p[0], 0))
            await self.w.drain()


async def main():
    pfad = sys.argv[1]
    if os.path.exists(pfad): os.unlink(pfad)

    async def verbunden(r, w):
        sagen('QEMU verbunden')
        try: await Chip(r, w).run()
        except asyncio.IncompleteReadError: sagen('QEMU getrennt')
    srv = await asyncio.start_unix_server(verbunden, pfad)
    async with srv:
        await srv.serve_forever()

asyncio.run(main())
