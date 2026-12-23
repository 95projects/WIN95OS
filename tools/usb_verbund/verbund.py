#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Virtuelles USB-Verbundgeraet (Massenspeicher + CDC-ACM) als usbredir-Server fuer QEMU. Nur zum Testen der
Zuordnung je Schnittstelle (usb.c / usb_seriell.c / usb_msc.c). Erfundene Kennung 1209:0001 (Testbereich).
Aufruf: verbund.py <unix-socket> [cdcfirst]
QEMU:   -chardev socket,id=r,path=<unix-socket> -device usb-redir,chardev=r,bus=xhci.0
Der CDC-Teil sendet nach dem Oeffnen den Text "VERBUND-OK" und schickt empfangene Bytes zurueck (Echo)."""
import asyncio, struct, sys, os, logging

logging.basicConfig(level=os.environ.get('LOG', 'WARNING'))
log = logging.getLogger('verbund')
HELLO, DEVICE_CONNECT, RESET, INTERFACE_INFO, EP_INFO, SET_CONFIGURATION, GET_CONFIGURATION, CONFIGURATION_STATUS = 0, 1, 3, 4, 5, 6, 7, 8
SET_ALT_SETTING, GET_ALT_SETTING, ALT_SETTING_STATUS = 9, 10, 11
START_INT, STOP_INT, INT_STATUS, CANCEL = 15, 16, 17, 21
CONTROL_PACKET, BULK_PACKET = 100, 101
HDR = '<IIQ'; HDRN = 16
CDCFIRST = len(sys.argv) > 2 and sys.argv[2] == 'cdcfirst'

DEV = bytes([18, 1, 0x00, 0x02, 0, 0, 0, 64, 0x09, 0x12, 0x01, 0x00, 0x00, 0x01, 0, 0, 0, 1])
def ifd(n, cls, sub, pro, ne): return bytes([9, 4, n, 0, ne, cls, sub, pro, 0])
def epd(a, t, mp, iv=0): return bytes([7, 5, a, t, mp & 255, mp >> 8, iv])
MSC = ifd(0, 8, 6, 0x50, 2) + epd(0x81, 2, 64) + epd(0x02, 2, 64)
CDC = ifd(1, 2, 2, 1, 1) + bytes([5, 0x24, 0, 0x10, 1]) + epd(0x83, 3, 16, 10) + ifd(2, 0x0A, 0, 0, 2) + epd(0x84, 2, 64) + epd(0x05, 2, 64)
if CDCFIRST:
    BODY = (ifd(0, 2, 2, 1, 1) + bytes([5, 0x24, 0, 0x10, 1]) + epd(0x83, 3, 16, 10) + ifd(1, 0x0A, 0, 0, 2) + epd(0x84, 2, 64) + epd(0x05, 2, 64) +
            ifd(2, 8, 6, 0x50, 2) + epd(0x81, 2, 64) + epd(0x02, 2, 64))
else:
    BODY = MSC + CDC
CFG = bytes([9, 2]) + struct.pack('<H', 9 + len(BODY)) + bytes([3, 1, 0, 0x80, 50]) + BODY


class Redir:
    def __init__(self, r, w):
        self.r, self.w = r, w
        self.in_wait = {0x81: [], 0x84: []}   # (ident, laenge)
        self.in_data = {0x81: [], 0x84: []}
        self.cdc_offen = False
        self.csw = None

    def send(self, typ, ident, payload=b''):
        self.w.write(struct.pack(HDR, typ, len(payload), ident) + payload)

    def pump(self):
        for ep in (0x81, 0x84):
            while self.in_wait[ep] and self.in_data[ep]:
                ident, n = self.in_wait[ep].pop(0)
                d = self.in_data[ep].pop(0)[:n]
                self.send(BULK_PACKET, ident, struct.pack('<BBHIH', ep, 0, len(d), 0, 0) + d)

    def msc_cbw(self, d):
        if len(d) < 31 or d[:4] != b'USBC': return
        tag = d[4:8]; op = d[15]
        if op == 0x12: self.in_data[0x81].append(bytes([0, 0x80, 5, 2, 31, 0, 0, 0]) + b'TESTVERB' + b'VERBUND-STICK   ' + b'0001' + bytes(0)); st = 0
        elif op == 0x25: self.in_data[0x81].append(struct.pack('>II', 2047, 512)); st = 0
        elif op == 0x28: self.in_data[0x81].append(bytes(512 * max(1, struct.unpack('>H', d[22:24])[0]))); st = 0
        elif op in (0x00, 0x1E): st = 0
        else: st = 1
        self.in_data[0x81].append(b'USBS' + tag + struct.pack('<IB', 0, st))
        self.pump()

    async def run(self):
        caps = (1 << 1) | (1 << 4) | (1 << 5) | (1 << 6)
        self.w.write(struct.pack('<III', HELLO, 68, 0) + b'verbund'.ljust(64, b'\0') + struct.pack('<I', caps))
        hdr = await self.r.readexactly(12)
        t, ln, _ = struct.unpack('<III', hdr)
        await self.r.readexactly(ln)
        ifi = struct.pack('<I', 3) + bytes([0, 1, 2]) + bytes(29) + bytes([8, 2, 0x0A]) + bytes(29) + bytes([6, 2, 0]) + bytes(29) + bytes([0x50, 1, 0]) + bytes(29)
        if CDCFIRST:
            ifi = struct.pack('<I', 3) + bytes([0, 1, 2]) + bytes(29) + bytes([2, 0x0A, 8]) + bytes(29) + bytes([2, 0, 6]) + bytes(29) + bytes([1, 0, 0x50]) + bytes(29)
        self.send(INTERFACE_INFO, 0, ifi)
        types = bytearray([255] * 32); ivl = bytearray(32); ifs = bytearray(32); mps = [0] * 32
        types[0] = 0; mps[0] = 64; types[16] = 0; mps[16] = 64
        for a, t2, m in ((0x81, 2, 64), (0x84, 2, 64), (0x83, 3, 16)): types[16 + (a & 15)] = t2; mps[16 + (a & 15)] = m
        for a, t2, m in ((0x02, 2, 64), (0x05, 2, 64)): types[a & 15] = t2; mps[a & 15] = m
        ivl[16 + 3] = 10
        self.send(EP_INFO, 0, bytes(types) + bytes(ivl) + bytes(ifs) + struct.pack('<32H', *mps))
        self.send(DEVICE_CONNECT, 0, struct.pack('<BBBBHHH', 2, 0, 0, 0, 0x1209, 0x0001, 0x0100))
        await self.w.drain()
        while True:
            hdr = await self.r.readexactly(HDRN)
            t, ln, ident = struct.unpack(HDR, hdr)
            p = await self.r.readexactly(ln) if ln else b''
            self.handle(t, ident, p)
            await self.w.drain()

    def handle(self, t, ident, p):
        if t == CONTROL_PACKET:
            ep, req, rt, st, val, idx, ln = struct.unpack_from('<BBBBHHH', p)
            out = b''
            if rt == 0x80 and req == 6:
                out = (DEV if (val >> 8) == 1 else CFG if (val >> 8) == 2 else b'')[:ln]
            elif rt == 0xA1 and req == 0xFE:
                out = b'\0'[:ln]            # MSC Get Max LUN
            elif rt == 0x21 and req == 0x22:
                self.cdc_offen = bool(val & 1)
                if self.cdc_offen: self.in_data[0x84].append(b'VERBUND-OK\r\n'); self.pump()
                log.warning('CDC Steuerleitungen %x', val)
            elif rt == 0x21 and req == 0x20:
                log.warning('CDC Zeilenformat %s', p[10:].hex())
            self.send(CONTROL_PACKET, ident, struct.pack('<BBBBHHH', ep, req, rt, 0, val, idx, len(out)) + out)
        elif t == START_INT or t == STOP_INT:
            self.send(INT_STATUS, ident, struct.pack('<BB', 0, p[0]))
        elif t == BULK_PACKET:
            ep, st, ln, sid, lnh = struct.unpack_from('<BBHIH', p)
            ln |= lnh << 16
            if ep & 0x80:
                self.in_wait[ep].append((ident, ln)); self.pump()
            else:
                d = p[10:]
                if ep == 0x02: self.msc_cbw(d)
                elif ep == 0x05: self.in_data[0x84].append(d); self.pump(); log.warning('CDC empfangen %r', d)
                self.send(BULK_PACKET, ident, struct.pack('<BBHIH', ep, 0, ln & 0xFFFF, 0, ln >> 16))
        elif t == CANCEL:
            for k in self.in_wait: self.in_wait[k] = [b for b in self.in_wait[k] if b[0] != ident]
        elif t == SET_CONFIGURATION:
            self.send(CONFIGURATION_STATUS, ident, struct.pack('<BB', 0, p[0]))
        elif t == GET_CONFIGURATION:
            self.send(CONFIGURATION_STATUS, ident, struct.pack('<BB', 0, 1))
        elif t == SET_ALT_SETTING:
            self.send(ALT_SETTING_STATUS, ident, struct.pack('<BBB', 0, p[0], p[1]))
        elif t == GET_ALT_SETTING:
            self.send(ALT_SETTING_STATUS, ident, struct.pack('<BBB', 0, p[0], 0))


async def main():
    path = sys.argv[1]
    if os.path.exists(path): os.unlink(path)
    async def on_conn(r, w):
        log.warning('QEMU verbunden')
        try: await Redir(r, w).run()
        except asyncio.IncompleteReadError: log.warning('QEMU getrennt')
    srv = await asyncio.start_unix_server(on_conn, path)
    async with srv: await srv.serve_forever()
asyncio.run(main())
