#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Nachgebildetes Mobilfunkmodem im USB-Aufbau eines Quectel EG25-G (usbredir-Server fuer QEMU):
vier Schnittstellen der Klasse FF, 1 = NMEA (Gespraechston), 2 = AT. Alle Werte sind erfunden.
Aufruf: modem_redir.py <unix-socket>
MODEM_STEUER=Datei: Zeilen darin werden als Meldung am AT-Anschluss ausgegeben (z. B. RING).
TONAUS=Datei: am NMEA-Anschluss empfangener Ton (zum Modem) wird dorthin geschrieben."""
import asyncio, struct, sys, os

HELLO, DEVICE_CONNECT, RESET, INTERFACE_INFO, EP_INFO, SET_CONFIGURATION, GET_CONFIGURATION, CONFIGURATION_STATUS = 0, 1, 3, 4, 5, 6, 7, 8
SET_ALT, GET_ALT, ALT_STATUS, CANCEL, CONTROL, BULK = 9, 10, 11, 21, 100, 101
DEV = bytes([18, 1, 0, 2, 0, 0, 0, 64, 0x7C, 0x2C, 0x25, 0x01, 0x18, 3, 0, 0, 0, 1])
BODY = b''
for i in range(4):
    BODY += bytes([9, 4, i, 0, 2, 0xFF, 0xFF, 0xFF, 0]) + bytes([7, 5, 0x81 + i, 2, 64, 0, 0]) + bytes([7, 5, 0x01 + i, 2, 64, 0, 0])
CFG = bytes([9, 2]) + struct.pack('<H', 9 + len(BODY)) + bytes([4, 1, 0, 0xA0, 250]) + BODY


def sagen(*a):
    print('[modem]', *a, flush=True)


class Modem:
    def __init__(self, r, w):
        self.r, self.w = r, w
        self.wartend = {0x81 + i: [] for i in range(4)}
        self.puffer = {0x81 + i: bytearray() for i in range(4)}
        self.zeile = bytearray()
        self.anruf = None          # None, 'ein', 'aus', 'aktiv'
        self.pcm = False
        self.ton = open(os.environ.get('TONAUS', '/tmp/modem_ton.raw'), 'wb')
        self.ton_n = 0

    def send(self, typ, ident, payload=b''):
        self.w.write(struct.pack('<IIQ', typ, len(payload), ident) + payload)

    def pumpen(self):
        for ep, q in self.wartend.items():
            while q and self.puffer[ep]:
                ident, n = q.pop(0)
                d = bytes(self.puffer[ep][:n]); del self.puffer[ep][:len(d)]
                self.send(BULK, ident, struct.pack('<BBHIH', ep, 0, len(d), 0, 0) + d)

    def at_aus(self, text):
        self.puffer[0x83] += text.replace('\n', '\r\n').encode('latin-1')
        self.pumpen()

    def antwort(self, *zeilen, ende='OK'):
        self.at_aus('\n' + ''.join(z + '\n' for z in zeilen) + ('\n' + ende + '\n' if ende else ''))

    def befehl(self, c):
        u = c.upper()
        if u not in ('AT+CSQ', 'AT+CREG?', 'AT+CEREG?', 'AT+COPS?', 'AT+CPIN?', 'AT+CLCC'):
            sagen('Befehl', u[:3] + '...' if u.startswith('ATD') else u)
        if u in ('AT', 'ATE0', 'AT+CMEE=1', 'AT+CLIP=1', 'AT+CMGF=0', 'AT+CNMI=2,1,0,0,0', 'AT+CREG=1', 'AT+CEREG=1'): self.antwort()
        elif u == 'AT+CGMM': self.antwort('EG25-Testnachbau')
        elif u == 'AT+CPIN?': self.antwort('+CPIN: READY')
        elif u == 'AT+CSQ': self.antwort('+CSQ: 17,99')
        elif u == 'AT+CREG?': self.antwort('+CREG: 1,1')
        elif u == 'AT+CEREG?': self.antwort('+CEREG: 1,1')
        elif u == 'AT+COPS?': self.antwort('+COPS: 0,0,"Testnetz",7')
        elif u.startswith('AT+CMGL='): self.antwort()
        elif u == 'AT+QPCMV=1,0': self.pcm = True; self.antwort()
        elif u == 'AT+QPCMV=0': self.pcm = False; self.antwort()
        elif u.startswith('AT+QGPSCFG') or u.startswith('AT+VTS'): self.antwort()
        elif u == 'ATA' and self.anruf == 'ein': self.anruf = 'aktiv'; self.antwort()
        elif u.startswith('ATD'): self.anruf = 'aktiv'; self.antwort()
        elif u == 'AT+CHUP': self.anruf = None; self.antwort()
        elif u == 'AT+CLCC':
            z = {'ein': '+CLCC: 1,1,4,0,0,"+49000000000",145', 'aktiv': '+CLCC: 1,0,0,0,0,"+49000000000",145'}.get(self.anruf)
            self.antwort(*([z] if z else []))
        else: self.antwort(ende='ERROR')

    async def steuerung(self):
        pfad = os.environ.get('MODEM_STEUER', '/tmp/modem.steuer'); gelesen = 0
        while True:
            await asyncio.sleep(0.3)
            try: zeilen = open(pfad).read().splitlines()
            except FileNotFoundError: continue
            for z in zeilen[gelesen:]:
                if z == 'RING':
                    self.anruf = 'ein'; self.at_aus('\nRING\n\n+CLIP: "+49000000000",145\n')
                elif z == 'ENDE':
                    self.anruf = None; self.at_aus('\nNO CARRIER\n')
            gelesen = len(zeilen)

    async def tonlauf(self):
        """waehrend eines Gespraechs alle 40 ms 640 Byte (8 kHz, 16 Bit) am NMEA-Anschluss"""
        loop = asyncio.get_running_loop(); start = None; n = 0
        while True:
            await asyncio.sleep(0.01)
            if not (self.pcm and self.anruf == 'aktiv'):
                start = None; continue
            if start is None: start = loop.time(); n = 0
            while n * 0.04 < loop.time() - start:
                d = bytearray()
                for i in range(320):
                    d += struct.pack('<h', 9000 if ((self.ton_n // 8) & 1) else -9000); self.ton_n += 1
                self.puffer[0x82] += d
                del self.puffer[0x82][:-6400]
                n += 1
            self.pumpen()

    async def run(self):
        caps = (1 << 1) | (1 << 4) | (1 << 5) | (1 << 6)
        self.w.write(struct.pack('<III', HELLO, 68, 0) + b'modemtest'.ljust(64, b'\0') + struct.pack('<I', caps))
        t, ln, _ = struct.unpack('<III', await self.r.readexactly(12))
        await self.r.readexactly(ln)
        ifi = struct.pack('<I', 4) + bytes([0, 1, 2, 3]) + bytes(28) + bytes([255] * 4) + bytes(28) + bytes([255] * 4) + bytes(28) + bytes([255] * 4) + bytes(28)
        self.send(INTERFACE_INFO, 0, ifi)
        types = bytearray([255] * 32); ivl = bytearray(32); ifs = bytearray(32); mps = [0] * 32
        types[0] = types[16] = 0; mps[0] = mps[16] = 64
        for i in range(4):
            for idx in (1 + i, 17 + i):
                types[idx] = 2; ifs[idx] = i; mps[idx] = 64
        self.send(EP_INFO, 0, bytes(types) + bytes(ivl) + bytes(ifs) + struct.pack('<32H', *mps))
        self.send(DEVICE_CONNECT, 0, struct.pack('<BBBBHHH', 2, 0, 0, 0, 0x2C7C, 0x0125, 0x0318))
        await self.w.drain()
        asyncio.get_running_loop().create_task(self.steuerung())
        asyncio.get_running_loop().create_task(self.tonlauf())
        while True:
            t, ln, ident = struct.unpack('<IIQ', await self.r.readexactly(16))
            p = await self.r.readexactly(ln) if ln else b''
            if t == CONTROL:
                ep, req, rt, st, val, idx, wl = struct.unpack_from('<BBBBHHH', p)
                out = b''
                if rt == 0x80 and req == 6:
                    out = (DEV if val >> 8 == 1 else CFG if val >> 8 == 2 else b'')[:wl]
                self.send(CONTROL, ident, struct.pack('<BBBBHHH', ep, req, rt, 0, val, idx, len(out)) + out)
            elif t == BULK:
                ep, st, l, sid, lh = struct.unpack_from('<BBHIH', p)
                l |= lh << 16
                if ep & 0x80:
                    self.wartend[ep].append((ident, l)); self.pumpen()
                else:
                    d = p[10:]
                    if ep == 3:
                        for c in d:
                            if c == 13:
                                if self.zeile: self.befehl(self.zeile.decode('latin-1'))
                                self.zeile.clear()
                            elif c != 10: self.zeile.append(c)
                    elif ep == 2:
                        self.ton.write(d); self.ton.flush()
                    elif ep == 4 and d.startswith(b'AT'):
                        self.puffer[0x84] += b'\r\nERROR\r\n'; self.pumpen()
                    self.send(BULK, ident, struct.pack('<BBHIH', ep, 0, l & 0xFFFF, 0, l >> 16))
            elif t == CANCEL:
                for q in self.wartend.values(): q[:] = [b for b in q if b[0] != ident]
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
        try: await Modem(r, w).run()
        except asyncio.IncompleteReadError: sagen('QEMU getrennt')
    srv = await asyncio.start_unix_server(verbunden, pfad)
    async with srv:
        await srv.serve_forever()

asyncio.run(main())
