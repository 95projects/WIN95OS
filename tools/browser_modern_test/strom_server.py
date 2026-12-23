#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
# Copyright (c) 2026 Quadrat
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
# Testserver fuer WebSocket (Echo), Server-Sent-Events, grosse Downloads und Weiterleitung. Nur Standardbibliothek.
# Start: python3 strom_server.py [port]   -> Seite: http://<host>:<port>/net.html
import traceback, base64, hashlib, os, socket, struct, sys, threading, time
PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 8084
HERE = os.path.dirname(os.path.abspath(__file__))
ZAEHLER = 0
GUID = b'258EAFA5-E914-47DA-95CA-C5AB0DC85B11'

def lies_kopf(c):
    d = b''
    while b'\r\n\r\n' not in d:
        x = c.recv(4096)
        if not x: return None
        d += x
    return d

def ws_senden(c, op, data):
    h = bytes([0x80 | op])
    n = len(data)
    if n < 126: h += bytes([n])
    elif n < 65536: h += bytes([126]) + struct.pack('>H', n)
    else: h += bytes([127]) + struct.pack('>Q', n)
    c.sendall(h + data)

def ws_lesen(c):
    def genau(n):
        b = b''
        while len(b) < n:
            x = c.recv(n - len(b))
            if not x: raise EOFError
            b += x
        return b
    h = genau(2); op = h[0] & 15; n = h[1] & 127; m = h[1] & 128
    if n == 126: n = struct.unpack('>H', genau(2))[0]
    elif n == 127: n = struct.unpack('>Q', genau(8))[0]
    mask = genau(4) if m else b''
    d = genau(n)
    if m: d = bytes(b ^ mask[i % 4] for i, b in enumerate(d))
    return op, d

def bedienen(c):
    try:
        k = lies_kopf(c)
        if not k: return
        zeile = k.split(b'\r\n')[0].decode()
        pfad = zeile.split(' ')[1]
        kopf = {}
        for z in k.decode('latin1').split('\r\n')[1:]:
            if ':' in z: a, b = z.split(':', 1); kopf[a.strip().lower()] = b.strip()
        if kopf.get('upgrade', '').lower() == 'websocket':
            acc = base64.b64encode(hashlib.sha1(kopf['sec-websocket-key'].encode() + GUID).digest())
            prot = kopf.get('sec-websocket-protocol', '').split(',')[0].strip()
            r = b'HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ' + acc + b'\r\n'
            if prot: r += b'Sec-WebSocket-Protocol: ' + prot.encode() + b'\r\n'
            c.sendall(r + b'\r\n')
            print('WS offen, Origin =', kopf.get('origin'), flush=True)
            while True:
                op, d = ws_lesen(c)
                print('WS empfangen op=%d len=%d %r' % (op, len(d), d[:20]), flush=True)
                if op == 8:
                    ws_senden(c, 8, d[:2]); return
                if op == 9: ws_senden(c, 10, d)
                elif op in (1, 2):
                    if op == 1 and d == b'gross': ws_senden(c, 2, bytes(range(256)) * 400)      # 102400 Byte
                    elif op == 1 and d == b'ende': ws_senden(c, 8, struct.pack('>H', 4001) + b'Tschuess')
                    else: ws_senden(c, op, (b'echo:' + d) if op == 1 else d)
        elif pfad.startswith('/sse'):
            c.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-cache\r\nConnection: close\r\n\r\n')
            print('SSE offen, Last-Event-ID =', kopf.get('last-event-id'), flush=True)
            start = int(kopf.get('last-event-id', '0') or 0)
            c.sendall(b': Kommentar\r\nretry: 500\r\n\r\n')
            for i in range(start + 1, start + 4):
                c.sendall(('id: %d\ndata: Zeile A %d\ndata: Zeile B äöü\n\n' % (i, i)).encode())
                time.sleep(0.4)
            c.sendall(b'event: spezial\r\ndata: bunt\r\n\r\n')
            time.sleep(0.4)
            if start < 3: return     # Verbindung endet -> Client verbindet neu mit Last-Event-ID
            time.sleep(30)
        elif pfad.startswith('/gross'):
            n = 12 * 1024 * 1024
            c.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %d\r\nConnection: close\r\n\r\n' % n)
            blk = bytes((i * 7) & 255 for i in range(65536)); gesendet = 0
            while gesendet < n:
                c.sendall(blk[:min(65536, n - gesendet)]); gesendet += 65536
        elif pfad.startswith('/umleitung'):
            c.sendall(b'HTTP/1.1 302 Found\r\nLocation: /hallo.txt\r\nContent-Length: 0\r\nConnection: close\r\n\r\n')
        elif pfad.startswith('/status/'):
            code = int(pfad.split('/')[2].split('?')[0]); txt = {200: 'OK', 404: 'Not Found', 500: 'Internal Server Error', 503: 'Service Unavailable'}.get(code, 'X')
            body = ('Status %d\n' % code).encode()
            c.sendall(b'HTTP/1.1 %d %s\r\nContent-Type: text/plain\r\nContent-Length: %d\r\nConnection: close\r\n\r\n' % (code, txt.encode(), len(body)) + body)
        elif pfad.startswith('/zaehler'):
            global ZAEHLER
            ZAEHLER += 1; body = ('Netz %d' % ZAEHLER).encode()
            c.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: %d\r\nConnection: close\r\nCache-Control: no-store\r\n\r\n' % len(body) + body)
        elif pfad.startswith('/hallo.txt'):
            c.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 6\r\nConnection: close\r\n\r\nHallo\n')
        elif pfad.startswith('/langsam'):
            c.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nTransfer-Encoding: chunked\r\nConnection: close\r\n\r\n')
            for i in range(5):
                t = ('Stueck %d\n' % i).encode()
                c.sendall(b'%x\r\n' % len(t) + t + b'\r\n'); time.sleep(0.6)
            c.sendall(b'0\r\n\r\n')
        else:
            n = pfad.lstrip('/').split('?')[0] or 'net.html'
            try: d = open(os.path.join(HERE, n), 'rb').read()
            except OSError: d = b'nicht gefunden'
            ct = b'text/javascript' if n.endswith(('.js', '.mjs')) else b'application/wasm' if n.endswith('.wasm') else b'text/css' if n.endswith('.css') else b'application/json' if n.endswith('.json') else b'image/png' if n.endswith('.png') else b'text/html; charset=utf-8'
            c.sendall(b'HTTP/1.1 200 OK\r\nContent-Type: ' + ct + b'\r\nContent-Length: %d\r\nConnection: close\r\n\r\n' % len(d) + d)
    except Exception as e:
        print('Fehler', repr(e), pfad if 'pfad' in dir() else '', flush=True)
    finally:
        try: c.close()
        except Exception: pass

s = socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(('0.0.0.0', PORT)); s.listen(20)
print('lauscht auf', PORT, flush=True)
while True:
    c, _ = s.accept(); threading.Thread(target=bedienen, args=(c,), daemon=True).start()
