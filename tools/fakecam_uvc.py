#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
"""Virtuelle UVC-Kamera (usbredir-Server) fuer QEMU: High-Speed, MJPEG 640x480/320x240 + YUY2 160x120, Isochron-IN.
Aufruf: fakecam.py <unix-socket>      QEMU: -chardev socket,id=r,path=<sock> -device usb-redir,chardev=r
"""
import asyncio, struct, sys, os, io, time, logging
from PIL import Image, ImageDraw
logging.basicConfig(level=os.environ.get('LOG', 'WARNING')); log = logging.getLogger('cam')

HELLO, DEVICE_CONNECT, DEVICE_DISCONNECT, RESET, INTERFACE_INFO, EP_INFO, SET_CONFIGURATION, GET_CONFIGURATION, \
    CONFIGURATION_STATUS, SET_ALT_SETTING, GET_ALT_SETTING, ALT_SETTING_STATUS, START_ISO, STOP_ISO, ISO_STATUS = range(15)
CANCEL = 21
CONTROL_PACKET, BULK_PACKET, ISO_PACKET = 100, 101, 102
HDR = '<IIQ'; HDRN = 16

def strip_dht(d):
    out = bytearray(d[:2]); i = 2
    while i < len(d):
        m = d[i + 1]
        if m == 0xDA: out += d[i:]; break
        l = struct.unpack('>H', d[i + 2:i + 4])[0]
        if m != 0xC4: out += d[i:i + 2 + l]
        i += 2 + l
    return bytes(out)

def make_frames(w, h, n=30):
    fr = []
    for k in range(n):
        im = Image.new('RGB', (w, h))
        px = im.load()
        for y in range(h):
            for x in range(w):
                px[x, y] = ((x * 255 // w + k * 8) & 255, y * 255 // h, 128)
        d = ImageDraw.Draw(im)
        bx = (k * (w - 60) // n)
        d.rectangle([bx, h // 2 - 30, bx + 60, h // 2 + 30], fill=(255, 255, 0))
        d.text((10, 10), 'FRAME %d' % k, fill=(255, 255, 255))
        b = io.BytesIO(); im.save(b, 'JPEG', quality=70); fr.append(strip_dht(b.getvalue()))
    return fr

def yuy2_frame(w, h, k):
    out = bytearray()
    for y in range(h):
        for x in range(0, w, 2):
            Y = (x * 255 // w + k * 8) & 255
            out += bytes([Y, 128, Y, 128])
    return bytes(out)

DEV_DESC = bytes([18, 1, 0x00, 0x02, 0xEF, 0x02, 0x01, 64, 0x34, 0x12, 0xCA, 0xFE, 0x00, 0x01, 0, 0, 0, 1])

def ep_desc(addr, mpsraw): return bytes([7, 5, addr, 5, mpsraw & 255, mpsraw >> 8, 1])
def build_cfg():
    vc_hdr = bytes([13, 0x24, 1, 0x00, 0x01, 13, 0, 0, 0, 0, 0, 1, 1])        # bcdUVC 1.00
    vc = bytes([9, 4, 0, 0, 0, 0x0E, 1, 0, 0]) + vc_hdr
    # Formate: 1 = MJPEG (Frames 1: 640x480, 2: 320x240), 2 = YUY2 (Frame 1: 160x120)
    def frame(idx, w, h, ivs, subtype):
        size = w * h * 2
        d = bytes([0, 0x24, subtype, idx, 0]) + struct.pack('<HHIIII', w, h, 100000, 100000000, size, ivs[0]) + bytes([len(ivs)])
        for iv in ivs: d += struct.pack('<I', iv)
        return bytes([len(d)]) + d[1:]
    fm = bytes([11, 0x24, 6, 1, 2, 1, 1, 0, 0, 0, 0])
    fr1 = frame(1, 640, 480, [333333, 666666, 1000000], 7)
    fr2 = frame(2, 320, 240, [333333, 666666], 7)
    fy = bytes([27, 0x24, 4, 2, 1]) + b'YUY2' + bytes.fromhex('00001000800000aa00389b71') + bytes([16, 1, 0, 0, 0, 0])
    fy2 = frame(1, 160, 120, [333333, 666666], 5)
    body = fm + fr1 + fr2 + fy + fy2
    total = 15 + len(body)
    inh = bytes([15, 0x24, 1, 2, total & 255, total >> 8, 0x81, 0, 0, 0, 0, 0, 1, 0, 0])
    vs0 = bytes([9, 4, 1, 0, 0, 0x0E, 2, 0, 0]) + inh + body
    alts = b''
    for a, raw in ((1, 256), (2, 1024), (3, 0x1400)):
        alts += bytes([9, 4, 1, a, 1, 0x0E, 2, 0, 0]) + ep_desc(0x81, raw)
    iad = bytes([8, 0x0B, 0, 2, 0x0E, 3, 0, 0])
    b = iad + vc + vs0 + alts
    if not os.environ.get('NOMIK'):
        ac = bytes([9, 4, 2, 0, 0, 1, 1, 0, 0]) + bytes([9, 0x24, 1, 0, 1, 9, 0, 1, 3])
        as0 = bytes([9, 4, 3, 0, 0, 1, 2, 0, 0])
        as1 = bytes([9, 4, 3, 1, 1, 1, 2, 0, 0]) + bytes([7, 0x24, 1, 1, 1, 1, 0]) + \
            bytes([8 + 6, 0x24, 2, 1, 1, 2, 16, 2]) + (16000).to_bytes(3, 'little') + (48000).to_bytes(3, 'little') + \
            bytes([9, 5, 0x82, 5, 100, 0, 4, 0, 0]) + bytes([7, 0x25, 1, 1, 0, 0, 0])
        # Format-Deskriptor: Laenge 8 + 3*nf
        b += bytes([8, 0x0B, 2, 2, 1, 0, 0, 0]) + ac + as0 + as1
    nif = 4 if not os.environ.get('NOMIK') else 2
    return bytes([9, 2]) + struct.pack('<H', 9 + len(b)) + bytes([nif, 1, 0, 0x80, 250]) + b
CFG = build_cfg()
ALT_MPS = {0: 0, 1: 256, 2: 1024, 3: 3072}

class Cam:
    def __init__(s, r, w): s.r, s.w = r, w; s.alt = 0; s.aalt = 0; s.atask = None; s.rate = 48000; s.stream = False; s.probe = b''; s.commit = None; s.task = None
    def send(s, typ, ident, payload=b''): s.w.write(struct.pack(HDR, typ, len(payload), ident) + payload)
    def ep_info(s):
        types = bytearray([255] * 32); ivl = bytearray(32); ifs = bytearray(32); mps = [0] * 32
        types[0] = 0; mps[0] = 64; types[16] = 0; mps[16] = 64
        if s.alt:
            types[17] = 1; ivl[17] = 1; ifs[17] = 1; mps[17] = ALT_MPS[s.alt]
        if getattr(s, 'aalt', 0):
            types[18] = 1; ivl[18] = 4; ifs[18] = 3; mps[18] = 100
        return bytes(types) + bytes(ivl) + bytes(ifs) + struct.pack('<32H', *mps)
    async def run(s):
        caps = (1 << 1) | (1 << 4) | (1 << 5) | (1 << 6)
        s.w.write(struct.pack('<III', HELLO, 68, 0) + b'fakecam'.ljust(64, b'\0') + struct.pack('<I', caps))
        hdr = await s.r.readexactly(12); t, ln, _ = struct.unpack('<III', hdr); await s.r.readexactly(ln)
        cls = bytes(32); 
        ifc = bytearray(32); sub = bytearray(32); pro = bytearray(32)
        n = 2; ifc[0] = ifc[1] = 0x0E; sub[0] = 1; sub[1] = 2
        if not os.environ.get('NOMIK'):
            n = 4; ifc[2] = ifc[3] = 1; sub[2] = 1; sub[3] = 2
        iface = struct.pack('<I', n) + bytes(ifnr for ifnr in [0, 1, 2, 3] + [0] * 28) + bytes(ifc) + bytes(sub) + bytes(pro)
        s.send(INTERFACE_INFO, 0, iface)
        s.send(EP_INFO, 0, s.ep_info())
        s.send(DEVICE_CONNECT, 0, struct.pack('<BBBBHHH', 2, 0xEF, 2, 1, 0x1234, 0xFECA, 0x0100))
        await s.w.drain()
        while True:
            hdr = await s.r.readexactly(HDRN); t, ln, ident = struct.unpack(HDR, hdr)
            p = await s.r.readexactly(ln) if ln else b''
            s.handle(t, ident, p); await s.w.drain()
    def handle(s, t, ident, p):
        if t != CONTROL_PACKET: log.warning('rx typ=%d len=%d %s', t, len(p), p[:8].hex())
        else: log.warning('ctl rt=%02x req=%02x val=%04x idx=%04x', p[2], p[1], struct.unpack_from('<H', p, 4)[0], struct.unpack_from('<H', p, 6)[0])
        if t == CONTROL_PACKET:
            ep, req, rt, st, val, idx, ln = struct.unpack_from('<BBBBHHH', p); data = p[10:]
            out = b''; status = 0
            if rt == 0x80 and req == 6:
                typ = val >> 8
                if typ == 1: out = DEV_DESC
                elif typ == 2: out = CFG
                elif typ == 3: out = bytes([4, 3, 9, 4]) if (val & 255) == 0 else b''; status = 0 if out else 4
                out = out[:ln]
            elif rt == 0x22 and req == 1:      # SET_CUR Sampling Freq (Endpunkt)
                s.rate = int.from_bytes(bytes(data[:3]), 'little'); log.warning('AUDIO rate=%d', s.rate)
            elif rt == 0x21 and req == 1:      # SET_CUR
                if (val >> 8) == 1: s.probe = bytes(data)
                else: s.commit = bytes(data)
            elif rt == 0xA1 and req == 0x81:   # GET_CUR(probe)
                pr = bytearray(s.probe.ljust(26, b'\0'))
                fmt, frm = pr[2], pr[3]
                size = {(1, 1): 640 * 480 * 2, (1, 2): 320 * 240 * 2, (2, 1): 160 * 120 * 2}.get((fmt, frm), 0)
                if size == 0: pr[2] = 1; pr[3] = 1; size = 640 * 480 * 2
                struct.pack_into('<I', pr, 18, size)
                struct.pack_into('<I', pr, 22, 800 if pr[2] == 1 else 3000)   # dwMaxPayloadTransferSize
                out = bytes(pr)[:ln]
            hd = struct.pack('<BBBBHHH', ep, req, rt, status, val, idx, len(out))
            s.send(CONTROL_PACKET, ident, hd + out)
        elif t == SET_CONFIGURATION: s.send(CONFIGURATION_STATUS, ident, struct.pack('<BB', 0, p[0]))
        elif t == GET_CONFIGURATION: s.send(CONFIGURATION_STATUS, ident, struct.pack('<BB', 0, 1))
        elif t == SET_ALT_SETTING:
            ifn, alt = p[0], p[1]
            s.send(ALT_SETTING_STATUS, ident, struct.pack('<BBB', 0, ifn, alt))
            if ifn == 1:
                s.alt = alt; s.send(EP_INFO, 0, s.ep_info())
                if alt == 0 and s.task: s.task.cancel(); s.task = None; s.stream = False
            if ifn == 3:
                s.aalt = alt; s.send(EP_INFO, 0, s.ep_info())
                if alt == 0 and s.atask: s.atask.cancel(); s.atask = None
        elif t == GET_ALT_SETTING: s.send(ALT_SETTING_STATUS, ident, struct.pack('<BBB', 0, p[0], s.alt if p[0] == 1 else 0))
        elif t == START_ISO and p[0] == 0x82:
            s.send(ISO_STATUS, ident, struct.pack('<BB', 0, p[0]))
            if s.atask: s.atask.cancel()
            if not os.environ.get('NOISO'): s.atask = asyncio.get_event_loop().create_task(s.apump(p[0]))
        elif t == STOP_ISO and p[0] == 0x82:
            s.send(ISO_STATUS, ident, struct.pack('<BB', 0, p[0]))
            if s.atask: s.atask.cancel(); s.atask = None
        elif t == START_ISO:
            s.send(ISO_STATUS, ident, struct.pack('<BB', 0, p[0]))
            if s.task: s.task.cancel()
            if not os.environ.get('NOISO'): s.task = asyncio.get_event_loop().create_task(s.pump(p[0]))
        elif t == STOP_ISO:
            s.send(ISO_STATUS, ident, struct.pack('<BB', 0, p[0]))
            if s.task: s.task.cancel(); s.task = None
        elif t in (RESET, 24, CANCEL): pass
        else: log.warning('typ %d', t)
    async def apump(s, ep):
        import math
        ph = 0.0; t0 = time.monotonic(); n = 0
        try:
            while True:
                fr = s.rate // 1000
                buf = bytearray()
                for i in range(fr):
                    buf += struct.pack('<h', int(12000 * math.sin(ph))); ph += 2 * math.pi * 440 / s.rate
                s.send(ISO_PACKET, 0, struct.pack('<BBH', ep, 0, len(buf)) + bytes(buf))
                n += 1
                await s.w.drain()
                await asyncio.sleep(max(0, t0 + n * 0.001 - time.monotonic()))
        except asyncio.CancelledError:
            pass
    async def pump(s, ep):
        pr = s.commit or s.probe.ljust(26, b'\0')
        fmt, frm = pr[2], pr[3]
        if fmt == 1:
            fr = make_frames(*((640, 480) if frm == 1 else (320, 240)))
        else:
            fr = [yuy2_frame(160, 120, k) for k in range(20)]
        maxp = ALT_MPS[s.alt] - 12 if ALT_MPS[s.alt] <= 1024 else 800 - 12
        maxp = min(maxp, 788)
        fid = 0; k = 0; t0 = time.monotonic(); sent = 0
        try:
            while True:
                data = fr[k % len(fr)]; k += 1; fid ^= 1
                off = 0
                while off < len(data):
                    chunk = data[off:off + maxp]; off += len(chunk)
                    info = fid | (2 if off >= len(data) else 0) | 0x4  # PTS-Bit gesetzt, wir senden 12 Byte Kopf
                    hdr = bytes([12, info]) + struct.pack('<IIH', k * 1000, 0, 0)
                    pk = hdr + chunk
                    s.send(ISO_PACKET, 0, struct.pack('<BBH', ep, 0, len(pk)) + pk)
                    sent += 1
                    await s.w.drain()
                    await asyncio.sleep(0.001)
                # Luecke zwischen Bildern: Kopf-only-Pakete
                for _ in range(3):
                    s.send(ISO_PACKET, 0, struct.pack('<BBH', ep, 0, 12) + bytes([12, fid]) + bytes(10))
                    await asyncio.sleep(0.001)
        except asyncio.CancelledError:
            pass

async def main():
    path = sys.argv[1]
    if os.path.exists(path): os.unlink(path)
    async def on_conn(r, w):
        log.warning('QEMU verbunden')
        try: await Cam(r, w).run()
        except (asyncio.IncompleteReadError, ConnectionResetError): log.warning('QEMU getrennt')
    srv = await asyncio.start_unix_server(on_conn, path)
    async with srv: await srv.serve_forever()
asyncio.run(main())
