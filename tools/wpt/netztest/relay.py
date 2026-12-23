#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Test-Relay: DNS (alle Namen -> 10.0.2.2) und transparente Weiterleitung von :443 (SNI) / :80 (Host) ueber den HTTPS-Proxy
import socket, threading, struct, sys, time, os
PROXY = ('127.0.0.1', int(os.environ.get('PP', '45613')))
LOG = open('/tmp/relay.log', 'a', buffering=1)
def log(*a): LOG.write('%.3f ' % time.time() + ' '.join(str(x) for x in a) + '\n')
def dns():
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(('127.0.0.1', 53))
    while True:
        d, a = s.recvfrom(2048)
        try:
            i = 12; name = []
            while d[i]: name.append(d[i+1:i+1+d[i]].decode()); i += d[i] + 1
            qt = struct.unpack('>H', d[i+1:i+3])[0]; q = d[12:i+5]
            hdr = d[:2] + b'\x81\x80' + d[4:6] + (b'\x00\x01' if qt == 1 else b'\x00\x00') + b'\x00\x00\x00\x00'
            r = hdr + q + ((b'\xc0\x0c\x00\x01\x00\x01\x00\x00\x00\x3c\x00\x04' + bytes([10,0,2,2])) if qt == 1 else b'')
            s.sendto(r, a); log('DNS', '.'.join(name), qt)
        except Exception as e: log('DNSERR', e)
def sni(b):
    try:
        i = 5 + 4 + 2 + 32; sl = b[i]; i += 1 + sl
        cl = struct.unpack('>H', b[i:i+2])[0]; i += 2 + cl
        i += 1 + b[i]; el = struct.unpack('>H', b[i:i+2])[0]; i += 2; e = i + el
        while i < e:
            t, l = struct.unpack('>HH', b[i:i+4]); i += 4
            if t == 0: return b[i+5:i+5+struct.unpack('>H', b[i+3:i+5])[0]].decode()
            i += l
    except Exception: pass
    return None
def pipe(a, b, tag, zaehl):
    try:
        while True:
            d = a.recv(65536)
            if not d: break
            zaehl[0] += len(d); b.sendall(d)
    except Exception: pass
    try: b.shutdown(socket.SHUT_WR)
    except Exception: pass
def handle(c, port):
    t0 = time.time()
    try:
        c.settimeout(20); d = c.recv(16384)
        if port == 443: host = sni(d)
        else:
            host = None
            for z in d.split(b'\r\n'):
                if z.lower().startswith(b'host:'): host = z[5:].strip().decode().split(':')[0]
        if not host: log('KEINHOST', port); c.close(); return
        p = socket.create_connection(PROXY); p.sendall(('CONNECT %s:%d HTTP/1.1\r\nHost: %s:%d\r\n\r\n' % (host, port, host, port)).encode())
        r = b''
        while b'\r\n\r\n' not in r: r += p.recv(4096)
        if b' 200' not in r.split(b'\r\n')[0]: log('PROXYFEHL', host, r[:80]); c.close(); p.close(); return
        p.sendall(d); c.settimeout(None)
        up = [len(d)]; down = [0]
        th = threading.Thread(target=pipe, args=(c, p, 'up', up)); th.start()
        pipe(p, c, 'down', down); th.join()
        log('VERB', host, port, 'hoch', up[0], 'runter', down[0], 'dauer %.1f' % (time.time() - t0))
    except Exception as e: log('FEHLER', e)
    finally:
        try: c.close()
        except Exception: pass
def lausch(port):
    s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(('0.0.0.0', port)); s.listen(64)
    while True:
        c, a = s.accept(); threading.Thread(target=handle, args=(c, port), daemon=True).start()
threading.Thread(target=dns, daemon=True).start()
threading.Thread(target=lausch, args=(80,), daemon=True).start()
lausch(443)
